#include "packages.h"
#include <archive.h>
#include <archive_entry.h>
#include <memory>

static void check(bool ok, QString why) {
    if (!ok)
        throw std::runtime_error(why.toStdString());
}
QString host() {
#ifdef Q_OS_WIN
    return "windows-x64";
#else
    return "linux-x64";
#endif
}
QString binary(QString name) {
#ifdef Q_OS_WIN
    name += ".exe";
#endif
    return name;
}
QString branch(QString version) {
    static QRegularExpression valid(R"(^(0|[1-9][0-9]{0,5})\.(0|[1-9][0-9]{0,5})\.(0|[1-9][0-9]{0,5})$)");
    check(valid.match(version).hasMatch(), "Expected major.minor.patch");
    return version.section('.', 0, 1);
}
QString slot(QString root, QJsonObject item, QString engine) {
    auto kind = item["kind"].toString(), v = item["version"].toString();
    auto line = branch(v);
    if (kind == "engine")
        return root + "/engines/" + line;
    if (kind == "hub")
        return root + "/hub/" + v;
    auto target = item["target"].toString();
    check(kind == "toolchain" && (target == "windows" || target == "linux" || target == "switch"),
          "Unknown package type");
    check(branch(engine) == branch(item["engine"].toString()), "Incompatible plugin");
    return root + "/engines/" + branch(engine) + "/sdk/" + target;
}
QList<QJsonObject> resolve(QJsonArray catalog, QStringList ids, QString engine) {
    QList<QJsonObject> result;
    QSet<QString> done, pending;
    std::function<void(QString)> visit = [&](QString id) {
        if (done.contains(id))
            return;
        check(!pending.contains(id), "Circular dependency: " + id);
        pending.insert(id);
        for (auto value : catalog) {
            auto p = value.toObject();
            if (p["id"].toString() != id || p["host"].toString() != host())
                continue;
            slot(".", p, engine);
            for (auto dep : p["dependencies"].toArray())
                visit(dep.toString());
            result.append(p);
            done.insert(id);
            pending.remove(id);
            return;
        }
        check(false, "Missing compatible package: " + id);
    };
    for (auto id : ids)
        visit(id);
    return result;
}
void unpack(QString file, QString stage, qint64 limit, const std::atomic<bool> *cancel) {
    std::unique_ptr<archive, decltype(&archive_read_free)> ar(archive_read_new(), archive_read_free);
    auto a = ar.get();
    archive_read_support_format_zip(a);
#ifdef Q_OS_WIN
    check(archive_read_open_filename_w(a, file.toStdWString().c_str(), 65536) == ARCHIVE_OK,
          "Invalid archive");
#else
    check(archive_read_open_filename(a, QFile::encodeName(file), 65536) == ARCHIVE_OK, "Invalid archive");
#endif
    archive_entry *e = nullptr;
    int status, count = 0;
    while ((status = archive_read_next_header(a, &e)) == ARCHIVE_OK) {
        check(!cancel || !*cancel, "Installation cancelled");
        check(++count <= 100000 && !archive_entry_symlink(e) && !archive_entry_hardlink(e), "Unsafe entry");
        QString path = QString::fromUtf8(archive_entry_pathname_utf8(e));
        if (path.endsWith('/'))
            path.chop(1);
        for (auto part : path.split('/')) {
            check(!part.isEmpty() && !part.endsWith('.') && !part.endsWith(' ') && !part.contains('\\') &&
                      !part.contains(':') &&
                      !part.contains(QRegularExpression("(?i)^(con|prn|aux|nul|com[0-9]|lpt[0-9])([.]|$)")),
                  "Unsafe path: " + path);
        }
        if (archive_entry_filetype(e) == AE_IFDIR)
            continue;
        check(archive_entry_filetype(e) == AE_IFREG, "Expected regular file");
        QFile out(stage + "/" + path);
        check(QDir().mkpath(QFileInfo(out).absolutePath()) &&
                  out.open(QIODevice::WriteOnly | QIODevice::NewOnly),
              "Cannot create " + path);
        char buf[65536];
        for (;;) {
            auto n = archive_read_data(a, buf, sizeof buf);
            if (!n)
                break;
            check(n > 0 && (limit -= n) >= 0 && out.write(buf, n) == n, "Invalid size or disk full");
        }
        check(out.flush(), "Write failed");
#ifndef Q_OS_WIN
        if (archive_entry_perm(e) & 0111)
            check(out.setPermissions(out.permissions() | QFileDevice::ExeOwner), "Cannot set permissions");
#endif
    }
    check(status == ARCHIVE_EOF, "Corrupt ZIP");
}
void swapInstall(QString source, QString dest) {
    QDir dir;
    auto backup = dest + ".previous";
    check(!QFileInfo(dest).isSymLink() && !QFileInfo(backup).isSymLink(), "Unexpected link");
    if (!dir.exists(dest) && dir.exists(backup))
        check(dir.rename(backup, dest), "Restore failed");
    bool old = dir.exists(dest);
    if (old) {
        check(QFileInfo(dest + "/.hub.json").isFile(), "Existing unmanaged installation");
        if (dir.exists(backup))
            check(QFileInfo(backup + "/.hub.json").isFile() && QDir(backup).removeRecursively(),
                  "Backup busy");
        check(dir.rename(dest, backup), "Close running editors and retry");
    }
    if (!dir.rename(source, dest)) {
        if (old)
            check(dir.rename(backup, dest), "Restore from " + backup);
        check(false, "Could not activate package");
    }
}
void install(QString file, QJsonObject item, QString dest, const std::atomic<bool> *cancel) {
    QFile in(file);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    check(in.open(QIODevice::ReadOnly) && in.size() == item["bytes"].toDouble() && hash.addData(&in) &&
              hash.result().toHex() == item["sha256"].toString().toLatin1(),
          "Package checksum or length mismatch");
    QString parent = QFileInfo(dest).absolutePath();
    check(QDir().mkpath(parent), "Cannot create installation folder");
    QLockFile lock(dest + ".lock");
    check(lock.tryLock(), "Installation busy");
    QTemporaryDir temp(parent + "/.stage-XXXXXX");
    auto limit = item["unpacked"].toDouble();
    check(temp.isValid() && limit > 0 && limit <= 8589934592. &&
              QStorageInfo(parent).bytesAvailable() >= limit,
          "Insufficient staging space");
    unpack(file, temp.path(), qint64(limit), cancel);
    auto kind = item["kind"].toString();
    auto entry = kind == "engine" ? binary("zephyra_editor")
                 : kind == "hub"  ? binary("zephyra-hub")
                                  : QString("player.manifest");
    QFileInfo exe(temp.filePath(entry));
    check(exe.isFile() && (kind == "toolchain" || exe.isExecutable()), "Missing or non-executable " + entry);
    QFile receipt(temp.filePath(".hub.json"));
    auto json = QJsonDocument(item).toJson();
    check(receipt.open(QIODevice::WriteOnly | QIODevice::NewOnly) && receipt.write(json) == json.size() &&
              receipt.flush(),
          "Cannot save receipt");
    receipt.close();
    check(!cancel || !*cancel, "Installation cancelled");
    swapInstall(temp.path(), dest);
}

Project readProject(QString path) {
    if (path.isEmpty())
        return {};
    QDir dir(path);
    auto files = dir.entryList({"*.zproject"}, QDir::Files);
    if (files.size() != 1)
        return {};
    QFile f(dir.filePath(files.first()));
    if (!f.open(QIODevice::ReadOnly) || f.readLine().trimmed() != "ZPROJECT 1")
        return {};
    Project p{dir.canonicalPath(), dir.dirName(), {}};
    while (!f.atEnd()) {
        auto line = QString::fromUtf8(f.readLine()).trimmed();
        if (line.startsWith("name "))
            p.name = line.section('"', 1, 1);
        if (line.startsWith("engine "))
            p.version = line.section('"', 1, 1);
    }
    return p;
}
QStringList recentPaths() {
#ifdef Q_OS_WIN
    QFile f(qEnvironmentVariable("APPDATA") + "/Zephyra/recent.txt");
#else
    QFile f(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/zephyra/recent.txt");
#endif
    QStringList paths;
    if (f.open(QIODevice::ReadOnly))
        while (!f.atEnd())
            paths << QString::fromUtf8(f.readLine()).section('\t', 0, 0);
    return paths;
}
void installAssets(QString file, QJsonObject item, QString project, QString engine,
                   const std::atomic<bool> *cancel) {
    auto p = readProject(project);
    check(!p.path.isEmpty() && (p.version.isEmpty() || branch(p.version) == branch(engine)) &&
              item["engine"] == engine && item["kind"] == "assets" &&
              item["hosts"].toArray().contains(host()) && item["dependencies"].isArray() &&
              item["dependencies"].toArray().isEmpty(),
          "Incompatible project or asset package");
    auto name = item["folder"].toString();
    check(QRegularExpression("^[a-zA-Z0-9_-]{1,96}$").match(name).hasMatch(), "Invalid folder");
    auto assets = p.path + "/Assets", dest = assets + "/" + name;
    check(!QFileInfo(assets).isSymLink() && QDir().mkpath(assets) && QDir(assets).canonicalPath() == assets &&
              !QFileInfo(dest).exists() && !QFileInfo(dest).isSymLink(),
          "Unsafe or existing asset folder");
    QFile input(file);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    check(input.open(QIODevice::ReadOnly) && input.size() == item["bytes"].toDouble() &&
              hash.addData(&input) && hash.result().toHex() == item["sha256"].toString().toLatin1(),
          "Invalid asset checksum");
    QTemporaryDir staging(p.path + "/.import-XXXXXX");
    check(staging.isValid(), "Cannot create staging folder");
    unpack(file, staging.path(), qMin<qint64>(1073741824LL, QStorageInfo(assets).bytesAvailable()), cancel);
    auto source = staging.filePath("Assets/" + name);
    check(QFileInfo(source).isDir(), "Asset folder missing");
    if (QFileInfo(staging.filePath("LICENSE")).isFile())
        check(QFile::copy(staging.filePath("LICENSE"), source + "/LICENSE"), "Cannot copy license");
    check((!cancel || !*cancel) && QDir().rename(source, dest), "Could not install assets or cancelled");
}
