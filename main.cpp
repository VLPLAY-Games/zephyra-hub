#include "packages.h"
#include <QtNetwork>
#include <QtWidgets>
#include <atomic>
#include <future>
static QString root;
static QString hubPath(QString version) { return root + "/hub/" + version + "/" + binary("zephyra-hub"); }
static QJsonObject readJson(QString path) {
    QFile file(path);
    if (file.open(QIODevice::ReadOnly))
        return QJsonDocument::fromJson(file.readAll()).object();
    return {};
}
static QString versionAt(QString path) { return readJson(path + "/.hub.json")["version"].toString(); }
static QString editor(QString line) { return root + "/engines/" + line + "/" + binary("zephyra_editor"); }
static QString label(QJsonObject p) {
    return p["id"].toString() + "   " + p["version"].toString() + "   " +
           QLocale().formattedDataSize(qint64(p["bytes"].toDouble()));
}
class Hub : public QWidget {
    QNetworkAccessManager net;
    std::atomic<bool> cancelInstall{false};
    std::future<QString> work;
    QTimer poll;
    void closeEvent(QCloseEvent *event) override {
        if (work.valid()) {
            cancelInstall = true;
            event->ignore();
            status->setText("Cancelling installation...");
            return;
        }
        QWidget::closeEvent(event);
    }
    QComboBox *installed = new QComboBox, *available = new QComboBox;
    QListWidget *extras = new QListWidget, *projects = new QListWidget;
    QLabel *status = new QLabel;
    QProgressBar *progress = new QProgressBar;
    QJsonArray catalog;
    QString source, requested;
    QNetworkReply *active = nullptr;
    QList<QJsonObject> queue;
    QString engine;
    bool busy = false;
    QWidget *controls = new QWidget;
    void error(QString text) {
        busy = false;
        controls->setEnabled(true);
        status->setText(text);
    }
    void refresh() {
        auto previous = installed->currentText();
        if (previous.isEmpty())
            previous = qEnvironmentVariable("ZEPHYRA_ENGINE_VERSION");
        installed->clear();
        QDir base(root + "/engines");
        for (auto line : base.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            auto v = versionAt(base.filePath(line));
            if (v.section('.', 0, 1) == line && QFileInfo(editor(line)).isExecutable())
                installed->addItem(v, line);
        }
        installed->setCurrentText(previous);
        available->clear();
        for (auto value : catalog) {
            auto p = value.toObject();
            if (p["kind"] == "engine" && p["host"] == host())
                available->addItem(label(p), p);
        }
        options();
    }
    void options() {
        extras->clear();
        auto v = available->currentData().toJsonObject()["version"].toString();
        if (!requested.isEmpty() && !installed->currentText().isEmpty())
            v = installed->currentText();
        if (v.isEmpty())
            v = installed->currentText();
        for (auto value : catalog) {
            auto p = value.toObject();
            if (p["kind"] != "toolchain" || p["host"] != host() || v.isEmpty() ||
                p["engine"].toString().section('.', 0, 1) != v.section('.', 0, 1))
                continue;
            auto row = new QListWidgetItem(label(p) + "   Beta", extras);
            row->setData(Qt::UserRole, p["id"].toString());
            row->setCheckState(!requested.isEmpty() && p["target"] == requested ? Qt::Checked
                                                                                : Qt::Unchecked);
        }
    }
    void next() {
        refresh();
        if (queue.empty()) {
            error("Installation complete");
            return;
        }
        auto p = queue.first();
        status->setText("Installing " + label(p));
        auto url = p["url"].toString();
        if (!url.contains("://")) {
            if (source.isEmpty() || QFileInfo(url).fileName() != url) {
                error("Invalid local package");
                return;
            }
            activate(source + "/" + url);
            return;
        }
        if (!url.startsWith("https://github.com/VLPLAY-Games/")) {
            error("Untrusted download source");
            return;
        }
        download(url, qint64(p["bytes"].toDouble()), false);
    }
    void activate(QString file, QSharedPointer<QTemporaryFile> keepAlive = {}) try {
        auto p = queue.first();
        auto dest = slot(root, p, engine);
        auto v = p["version"].toString();
        if (p["kind"] == "engine" &&
            QVersionNumber::fromString(versionAt(dest)) > QVersionNumber::fromString(v))
            throw std::runtime_error("Downgrade blocked. Use Roll back instead.");
        cancelInstall = false;
        progress->setRange(0, 0);
        work = std::async(std::launch::async, [this, file, p, dest, keepAlive]() -> QString {
            try {
                install(file, p, dest, &cancelInstall);
                return {};
            } catch (const std::exception &e) {
                return QString::fromUtf8(e.what());
            }
        });
        poll.start(50);
    } catch (const std::exception &e) {
        error(e.what());
    }
    void completed() try {
        if (!work.valid() || work.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        poll.stop();
        progress->setRange(0, 100);
        auto why = work.get();
        if (!why.isEmpty()) {
            error(why);
            return;
        }
        auto p = queue.first();
        auto v = p["version"].toString();
        if (p["kind"] == "hub") {
            if (!QProcess::startDetached(hubPath(v), {"--activate"}))
                throw std::runtime_error("Could not restart Hub. The previous version remains active.");
            qApp->quit();
            return;
        }
        queue.removeFirst();
        progress->setValue(100);
        QTimer::singleShot(0, this, [this] { next(); });
    } catch (const std::exception &e) {
        error(e.what());
    }
    void load(QByteArray bytes, QString folder) {
        auto doc = QJsonDocument::fromJson(bytes).object();
        if (doc["schema"] != 1 || !doc["packages"].isArray()) {
            error("Invalid catalog");
            return;
        }
        queue.clear();
        source = folder;
        catalog = doc["packages"].toArray();
        refresh();
        error("Catalog ready for " + host());
    }
    void download(QString url, qint64 limit, bool index, int retries = 2) {
        if (limit <= 0 || limit > 8589934592LL) {
            error("Invalid package length");
            return;
        }
        controls->setEnabled(false);
        busy = true;
        QNetworkRequest req{QUrl(url)};
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        req.setTransferTimeout(30000);
        auto file = QSharedPointer<QTemporaryFile>::create(root + "/download-XXXXXX");
        if (!file->open()) {
            error("Cannot create temporary file");
            return;
        }
        auto reply = active = net.get(req);
        reply->setReadBufferSize(262144);
        auto consume = [=] {
            auto chunk = reply->readAll();
            if (file->size() + chunk.size() > limit || file->write(chunk) != chunk.size()) {
                reply->abort();
                return;
            }
            progress->setValue(int(file->size() * 100 / limit));
        };
        connect(reply, &QNetworkReply::readyRead, this, consume);
        connect(reply, &QNetworkReply::finished, this, [=] {
            active = nullptr;
            reply->deleteLater();
            if (reply->error() != QNetworkReply::NoError) {
                if (retries && reply->error() != QNetworkReply::OperationCanceledError)
                    download(url, limit, index, retries - 1);
                else
                    error(reply->errorString());
                return;
            }
            if (!file->flush()) {
                error("Disk write failed");
                return;
            }
            if (index) {
                file->seek(0);
                load(file->readAll(), {});
            } else {
                file->close();
                activate(file->fileName(), file);
            }
        });
    }
    void plan(QString mode) try {
        auto item = available->currentData().toJsonObject();
        engine = mode == "engine" ? item["version"].toString() : installed->currentText();
        QStringList ids;
        if (mode == "hub") {
            auto newest = QVersionNumber::fromString(HUB_VERSION);
            for (auto value : catalog) {
                auto p = value.toObject();
                if (p["kind"] != "hub" || p["host"] != host())
                    continue;
                auto v = QVersionNumber::fromString(p["version"].toString());
                if (v > newest) {
                    ids = QStringList{p["id"].toString()};
                    newest = v;
                }
            }
            if (ids.empty()) {
                error("No newer Hub in this catalog");
                return;
            }
        } else {
            branch(engine);
            if (mode == "engine")
                ids << item["id"].toString();
            for (int i = 0; i < extras->count(); i++)
                if (extras->item(i)->checkState() == Qt::Checked)
                    ids << extras->item(i)->data(Qt::UserRole).toString();
            if (ids.empty()) {
                error("Select at least one plugin");
                return;
            }
        }
        auto proposed = resolve(catalog, ids, engine);
        QStringList details;
        qint64 size = 0;
        for (auto p : proposed) {
            auto kind = p["kind"].toString();
            if (kind != mode && !(mode == "engine" && kind == "toolchain"))
                throw std::runtime_error("Unexpected dependency type");
            auto dest = slot(root, p, engine);
            auto old = versionAt(dest);
            details << label(p) + (old.isEmpty() ? "" : "   replaces " + old);
            size += qint64(p["unpacked"].toDouble() + p["bytes"].toDouble());
        }
        if (size > QStorageInfo(root).bytesAvailable())
            throw std::runtime_error("Insufficient disk space");
        if (QMessageBox::question(this, "Install for " + host(),
                                  details.join("\n") + "\nSpace required: " +
                                      QLocale().formattedDataSize(size)) != QMessageBox::Yes)
            return;
        queue = proposed;
        controls->setEnabled(false);
        busy = true;
        next();
    } catch (const std::exception &e) {
        error(e.what());
    }

  public:
    Hub(QString target) : requested(target) {
        setWindowTitle("Zephyra Hub " HUB_VERSION);
        setWindowIcon(QIcon(qApp->applicationDirPath() + "/icon.png"));
        resize(760, 660);
        setStyleSheet(
            "QWidget{background:#171924;color:#f1f1f8;font-size:14px} "
            "QPushButton,QComboBox{padding:8px;background:#35384a;border-radius:5px} "
            "QPushButton:hover{background:#70526e} QListWidget{background:#222534;border:0;padding:8px} "
            "QProgressBar::chunk{background:#ef96bd}");
        auto layout = new QVBoxLayout(this);
        layout->addWidget(controls);
        auto grid = new QGridLayout(controls);
        auto button = [&](int row, int col, QString text, auto fn) {
            auto b = new QPushButton(text);
            grid->addWidget(b, row, col);
            connect(b, &QPushButton::clicked, this, fn);
        };
        grid->addWidget(new QLabel("<b>Zephyra</b>    /    " + host()), 0, 0);
        button(0, 1, "Open local catalog", [this] {
            auto name = QFileDialog::getOpenFileName(this, "Trusted package catalog", {}, "Catalog (*.json)");
            if (name.isEmpty())
                return;
            QFile f(name);
            if (f.open(QIODevice::ReadOnly)) {
                QSettings().setValue("catalog", name);
                load(f.read(2097152), QFileInfo(f).absolutePath());
            }
        });
        button(0, 2, "Refresh online",
               [this] { download("https://vlplay-games.github.io/zephyra-hub/index.json", 2097152, true); });
        grid->addWidget(new QLabel("Engines   /   Updates replace patches within one major.minor line"), 1, 0,
                        1, 3);
        grid->addWidget(available, 2, 0, 1, 2);
        button(2, 2, "Install / Update", [this] { plan("engine"); });
        grid->addWidget(new QLabel("Optional build plugins"), 3, 0);
        grid->addWidget(extras, 4, 0, 1, 3);
        grid->addWidget(new QLabel("Installed engines"), 5, 0);
        grid->addWidget(installed, 6, 0);
        button(6, 1, "Install plugins", [this] { plan("toolchain"); });
        button(6, 2, "Launch editor", [this] { launch({}); });
        button(7, 0, "Roll back", [this] { manage(true); });
        button(7, 1, "Remove engine", [this] { manage(false); });
        button(7, 2, "Update Hub", [this] { plan("hub"); });
        grid->addWidget(new QLabel("Projects   /   Open with selected engine"), 8, 0, 1, 3);
        grid->addWidget(projects, 9, 0, 1, 3);
        projects->addItems(QSettings().value("projects").toStringList());
        button(10, 0, "Add project", [this] {
            auto file = QFileDialog::getOpenFileName(this, "Select project", {}, "Projects (*.zproject)");
            if (file.isEmpty())
                return;
            auto path = QFileInfo(file).absolutePath();
            auto list = QSettings().value("projects").toStringList();
            if (!list.contains(path)) {
                list << path;
                projects->addItem(path);
                QSettings().setValue("projects", list);
            }
        });
        button(10, 1, "Open project", [this] {
            if (projects->currentItem())
                launch({projects->currentItem()->text()});
        });
        button(10, 2, "Retry remaining", [this] {
            if (!queue.empty()) {
                busy = true;
                controls->setEnabled(false);
                next();
            }
        });
        connect(available, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { options(); });
        status->setTextFormat(Qt::PlainText);
        status->setWordWrap(true);
        layout->addWidget(status);
        layout->addWidget(progress);
        auto cancel = new QPushButton("Cancel download");
        layout->addWidget(cancel);
        connect(cancel, &QPushButton::clicked, this, [this] {
            cancelInstall = true;
            if (active)
                active->abort();
        });
        connect(&poll, &QTimer::timeout, this, [this] { completed(); });
        refresh();
        auto local = QSettings().value("catalog", qApp->applicationDirPath() + "/index.json").toString();
        QFile f(local);
        if (!local.isEmpty() && f.open(QIODevice::ReadOnly))
            load(f.read(2097152), QFileInfo(f).absolutePath());
    }
    void launch(QStringList args) {
        if (installed->currentIndex() < 0)
            return;
        if (!args.empty()) {
            auto key =
                "projectEngines/" +
                QString::fromLatin1(
                    QCryptographicHash::hash(args.first().toUtf8(), QCryptographicHash::Sha256).toHex());
            auto previous = QSettings().value(key).toString();
            auto line = installed->currentData().toString();
            if (!previous.isEmpty() && previous != line &&
                QMessageBox::question(this, "Change engine line",
                                      "Open " + args.first() + " with " + line + " instead of " + previous +
                                          "? Back up the project first. Hub will not migrate any files.") !=
                    QMessageBox::Yes)
                return;
            QSettings().setValue(key, line);
        }
        qputenv("ZEPHYRA_ENGINE_VERSION", installed->currentText().toUtf8());
        qputenv("ZEPHYRA_HUB", qApp->applicationFilePath().toUtf8());
        auto path = editor(installed->currentData().toString());
        if (!QProcess::startDetached(path, args, QFileInfo(path).absolutePath()))
            error("Cannot start " + path);
    }
    void manage(bool rollback) {
        if (installed->currentIndex() < 0)
            return;
        auto path = root + "/engines/" + installed->currentData().toString();
        auto prev = path + ".previous";
        if (QFileInfo(path).isSymLink() || QFileInfo(prev).isSymLink() ||
            !QFileInfo(path + "/.hub.json").isFile()) {
            error("Only managed installations can be changed");
            return;
        }
        QLockFile lock(path + ".lock");
        if (!lock.tryLock()) {
            error("Engine installation busy");
            return;
        }
        if (QMessageBox::question(this, "Confirm", (rollback ? "Roll back " : "Remove ") + path + "?") !=
            QMessageBox::Yes)
            return;
        if (rollback) {
            auto tmp = path + ".rollback";
            QDir d;
            if (!QFileInfo(prev + "/.hub.json").isFile() || !d.rename(path, tmp)) {
                error("No backup or engine busy");
                return;
            }
            if (!d.rename(prev, path)) {
                d.rename(tmp, path);
                error("Rollback failed");
                return;
            }
            if (!d.rename(tmp, prev))
                error("Previous installation retained in " + tmp);
        } else if (!QDir(path).removeRecursively())
            error("Cannot remove engine");
        refresh();
    }
};
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setOrganizationName("VLPLAY-Games");
    app.setApplicationName("ZephyraHub");
    root = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QDir().mkpath(root);
    auto args = app.arguments();
    QSettings settings;
    if (args.contains("--activate") &&
        QFileInfo(app.applicationFilePath()) == QFileInfo(hubPath(HUB_VERSION)) &&
        versionAt(app.applicationDirPath()) == HUB_VERSION)
        settings.setValue("active", HUB_VERSION);
    auto current = settings.value("active").toString();
    if (QVersionNumber::fromString(current) > QVersionNumber::fromString(HUB_VERSION) &&
        QVersionNumber::fromString(current).toString() == current &&
        QProcess::startDetached(hubPath(current), args.mid(1)))
        return 0;
    Hub window(args.value(1) == "--plugins" ? args.value(2) : QString());
    window.show();
    if (args.contains("--smoke"))
        QTimer::singleShot(150, &app, &QApplication::quit);
    return app.exec();
}
