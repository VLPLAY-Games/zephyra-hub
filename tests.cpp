#include "packages.h"
#include <archive.h>
#include <archive_entry.h>
#define TEST(x)                                                                                              \
    do {                                                                                                     \
        if (!(x))                                                                                            \
            qFatal("Failed: " #x);                                                                           \
    } while (0)
template <class F> bool rejects(F fn) {
    try {
        fn();
        return false;
    } catch (const std::exception &) {
        return true;
    }
}
void zip(QString path, QString name, QJsonObject &item) {
    auto a = archive_write_new();
    archive_write_set_format_zip(a);
    TEST(archive_write_open_filename(a, QFile::encodeName(path)) == ARCHIVE_OK);
    auto e = archive_entry_new();
    archive_entry_set_pathname(e, name.toUtf8());
    archive_entry_set_filetype(e, AE_IFREG);
    archive_entry_set_perm(e, 0755);
    archive_entry_set_size(e, 4);
    TEST(archive_write_header(a, e) == ARCHIVE_OK);
    TEST(archive_write_data(a, "test", 4) == 4);
    archive_entry_free(e);
    archive_write_free(a);
    QFile f(path);
    TEST(f.open(QIODevice::ReadOnly));
    item["bytes"] = int(f.size());
    item["sha256"] =
        QString::fromLatin1(QCryptographicHash::hash(f.readAll(), QCryptographicHash::Sha256).toHex());
}
int main(int argc, char **argv) {
    QTemporaryDir root;
    TEST(root.isValid());
    if (argc == 3) {
        QFile index(QString::fromLocal8Bit(argv[1]));
        TEST(index.open(QIODevice::ReadOnly));
        auto p = QJsonDocument::fromJson(index.readAll()).object()["packages"].toArray().first().toObject();
        QFile project(root.filePath("Test.zproject"));
        TEST(project.open(QIODevice::WriteOnly));
        project.write("ZPROJECT 1\nengine \"0.1.0\"\n");
        project.close();
        installAssets(QString::fromLocal8Bit(argv[2]), p, root.path(), "0.1.0");
        TEST(QFileInfo(root.filePath("Assets/Starter/LICENSE")).isFile());
        TEST(QFileInfo(root.filePath("Assets/Starter/sprite2d/Demo.png")).isFile());
        return 0;
    }
    if (argc == 2) {
        QFile f(QString::fromLocal8Bit(argv[1]));
        TEST(f.open(QIODevice::ReadOnly));
        auto catalog = QJsonDocument::fromJson(f.readAll()).object()["packages"].toArray();
        QString version;
        QStringList ids;
        for (auto v : catalog) {
            auto p = v.toObject();
            if (p["host"] != host())
                continue;
            if (p["kind"] == "engine") {
                ids.prepend(p["id"].toString());
                version = p["version"].toString();
            } else
                ids << p["id"].toString();
        }
        TEST(!version.isEmpty());
        for (auto item : resolve(catalog, ids, version)) {
            auto file = QFileInfo(f).absolutePath() + "/" + item["url"].toString();
            auto dest = slot(root.path(), item, version);
            install(file, item, dest);
            qInfo() << "Verified" << item["id"].toString();
        }
        auto engine = root.filePath("engines/" + branch(version));
        for (auto target : {"native", "windows", "linux", "switch"}) {
            if (!QFileInfo::exists(engine + "/sdk/" + target))
                continue;
            QProcess child;
            child.setWorkingDirectory(engine);
            child.start(engine + "/" + binary("zephyra_editor"),
                        {"--build", "demo", "--release", "--target", target});
            TEST(child.waitForFinished(60000));
            qInfo() << child.readAllStandardOutput() << child.readAllStandardError();
            TEST(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0);
        }
        return 0;
    }
    QJsonObject p{
        {"id", "engine"}, {"host", host()}, {"kind", "engine"}, {"version", "1.0.0"}, {"unpacked", 32}};
    auto file = root.filePath("test.zip"), dest = slot(root.path(), p, {});
    zip(file, binary("zephyra_editor"), p);
    install(file, p, dest);
    p["version"] = "1.0.12";
    TEST(dest == slot(root.path(), p, {}));
    install(file, p, dest);
    TEST(QFileInfo(dest + ".previous/.hub.json").isFile());
    p["version"] = "1.1.0";
    TEST(dest != slot(root.path(), p, {}));
    install(file, p, slot(root.path(), p, {}));
    TEST(rejects([&] { branch("../2.0"); }));
    p["sha256"] = "bad";
    TEST(rejects([&] { install(file, p, dest); }));
    zip(file, "../escape", p);
    TEST(rejects([&] { install(file, p, dest); }));
    TEST(!QFileInfo(root.filePath("engines/escape")).exists());
    TEST(QFileInfo(dest + "/" + binary("zephyra_editor")).isFile());
    QJsonObject plugin{{"id", "cross"},      {"kind", "toolchain"}, {"host", host()},
                       {"version", "0.1.0"}, {"engine", "1.1.0"},   {"target", "linux"}};
    TEST(resolve({p, plugin}, {"engine", "cross"}, "1.1.0").size() == 2);
    TEST(rejects([&] { resolve({plugin}, {"cross"}, "1.0.0"); }));
    plugin["dependencies"] = QJsonArray{"cross"};
    TEST(rejects([&] { resolve({plugin}, {"cross"}, "1.1.0"); }));
    auto project = root.filePath("Game");
    TEST(QDir().mkpath(project));
    QFile descriptor(project + "/Demo.zproject");
    TEST(descriptor.open(QIODevice::WriteOnly));
    descriptor.write("ZPROJECT 1\nname \"My Game\"\nengine \"1.0.0\"\n");
    descriptor.close();
    TEST(readProject(project).name == "My Game");
    QJsonObject assets{{"kind", "assets"},
                       {"engine", "1.0.2"},
                       {"hosts", QJsonArray{host()}},
                       {"dependencies", QJsonArray{}},
                       {"folder", "Sample"}};
    zip(file, "Assets/Sample/mesh.obj", assets);
    TEST(rejects([&] { installAssets(file, assets, project, "1.1.0"); }));
    auto bad = assets;
    bad["engine"] = "1.1.0";
    TEST(rejects([&] { installAssets(file, bad, project, "1.1.0"); }));
    bad = assets;
    bad["sha256"] = "bad";
    TEST(rejects([&] { installAssets(file, bad, project, "1.0.2"); }));
    std::atomic<bool> stop{true};
    TEST(rejects([&] { installAssets(file, assets, project, "1.0.2", &stop); }));
    installAssets(file, assets, project, "1.0.2");
    TEST(rejects([&] { installAssets(file, assets, project, "1.0.2"); }));
    TEST(QFileInfo(project + "/Assets/Sample/mesh.obj").size() == 4);
    return 0;
}
