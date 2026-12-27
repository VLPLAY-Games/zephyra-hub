#include "packages.h"
#include <QtNetwork>
#include <QtWidgets>
#include <atomic>
#include <thread>
static QString translated(const QString &key, int lang) {
    static const char *const strings[][3] = {
    {"Cancel", "Отмена", "キャンセル"},
    {"Library", "Библиотека", "ライブラリ"},
    {"Assets", "Ассеты", "アセット"},
    {"Updates", "Обновления", "更新"},
    {"Engines & Plugins", "Движки и плагины", "エンジンとプラグイン"},
    {"Open local catalog", "Открыть каталог", "カタログを開く"},
    {"Launch editor", "Запустить редактор", "エディターを起動"},
    {"+   Install engine", "+   Установить движок", "+   エンジンを追加"},
    {"Add project", "Добавить проект", "プロジェクトを追加"},
    {"Open project", "Открыть проект", "プロジェクトを開く"},
    {"Install / Update", "Установить / обновить", "インストール・更新"},
    {"Install plugins for selected engine", "Установить плагины", "プラグインをインストール"},
    {"Roll back", "Откатить", "元に戻す"},
    {"Remove engine", "Удалить движок", "エンジンを削除"},
    {"Refresh assets", "Обновить список", "一覧を更新"},
    {"Install local ZIP", "Установить из ZIP", "ZIPから追加"},
    {"Install into project", "Установить в проект", "プロジェクトに追加"},
    {"Refresh online", "Обновить каталог", "カタログを更新"},
    {"Update Hub", "Обновить Hub", "Hubを更新"},
    {"Retry remaining", "Повторить оставшиеся", "残りを再試行"},
    {"ENGINE VERSIONS", "ВЕРСИИ ДВИЖКА", "エンジンのバージョン"},
    {"MY PROJECTS", "МОИ ПРОЕКТЫ", "マイプロジェクト"},
    {"AVAILABLE ENGINES    /    Select optional plugins before installation", "Доступные версии и дополнительные плагины", "利用可能なエンジンと追加プラグイン"},
    };
    if (lang == 1 || lang == 2)
        for (auto &row : strings)
            if (key == QLatin1String(row[0])) return QString::fromUtf8(row[lang]);
    return key;
}
static QString root;
static const QString pagesAssets = "https://vlplay-games.github.io/zephyra-assets/index.json";
static const QString rawAssets =
    "https://raw.githubusercontent.com/VLPLAY-Games/zephyra-assets/main/index.json";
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
    std::thread work;
    std::atomic<bool> finished{false};
    QString failure;
  public:
    ~Hub() override { if (work.joinable()) { cancelInstall = true; work.join(); } }
  private:
    QTimer poll;
    void closeEvent(QCloseEvent *event) override {
        if (work.joinable()) {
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
        if (installed->count() && installed->currentIndex() < 0)
            installed->setCurrentIndex(0);
        if (!previous.isEmpty())
            for (int i = 0; i < installed->count(); ++i)
                if (installed->itemData(i) == previous.section('.', 0, 1))
                    installed->setCurrentIndex(i);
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
            if (p["kind"] != "toolchain" || p["host"] != host() || v.isEmpty() || p["engine"] != v)
                continue;
            auto row = new QListWidgetItem(label(p) + "   Beta", extras);
            row->setData(Qt::UserRole, p["id"].toString());
            row->setCheckState(!requested.isEmpty() && p["target"] == requested ? Qt::Checked
                                                                                : Qt::Unchecked);
        }
    }
    void next() {
        if (destination.isEmpty() || (!queue.empty() && queue.first()["kind"] != "assets"))
            refresh();
        if (queue.empty()) {
            destination.clear();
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
        auto dest = p["kind"] == "assets" ? destination : slot(root, p, engine);
        auto v = p["version"].toString();
        if (p["kind"] == "engine" &&
            QVersionNumber::fromString(versionAt(dest)) > QVersionNumber::fromString(v))
            throw std::runtime_error("Downgrade blocked. Use Roll back instead.");
        cancelInstall = false;
        progress->setRange(0, 0);
        finished = false;
        failure.clear();
        work =
            std::thread([this, file, p, dest, keepAlive, version = engine]() {
                try {
                    if (p["kind"] == "assets")
                        installAssets(file, p, dest, version, &cancelInstall);
                    else
                        install(file, p, dest, &cancelInstall);
                } catch (const std::exception &e) {
                    failure = QString::fromUtf8(e.what());
                }
                finished = true;
            });
        poll.start(50);
    } catch (const std::exception &e) {
        error(e.what());
    }
    void completed() try {
        if (!work.joinable() || !finished)
            return;
        poll.stop();
        progress->setRange(0, 100);
        work.join();
        auto why = failure;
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
        req.setTransferTimeout(url == pagesAssets ? 6000 : 30000);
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
                if (index && url == pagesAssets && !cancelInstall) {
                    status->setText("Trying asset repository...");
                    download(rawAssets, limit, true);
                } else if (retries && reply->error() != QNetworkReply::OperationCanceledError)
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
                if (url.contains("/zephyra-assets/")) {
                    error("Asset catalog refreshed");
                    loadAssets(QJsonDocument::fromJson(file->readAll()).object());
                } else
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
        if (mode == "toolchain" && engine.isEmpty())
            throw std::runtime_error("Select an installed engine first.");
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
            if (kind == "toolchain" && p["engine"] != engine)
                throw std::runtime_error("Select plugins built for this engine patch.");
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
        destination.clear();
        queue = proposed;
        controls->setEnabled(false);
        busy = true;
        next();
    } catch (const std::exception &e) {
        error(e.what());
    }

    QTabWidget *pages = new QTabWidget;
    QComboBox *assets = new QComboBox;
    QLabel *description = new QLabel, *preview = new QLabel;
    QLineEdit *search = new QLineEdit;
    QString destination;
    QString selectedProject() const {
        auto row = projects->currentItem();
        return row && !row->isHidden() ? row->data(Qt::UserRole).toString() : QString();
    }
    void reloadProjects(QString select = {}) {
        if (select.isEmpty())
            select = selectedProject();
        auto list = recentPaths() + QSettings().value("projects").toStringList();
        projects->clear();
        QSet<QString> seen;
        for (auto path : list) {
            auto p = readProject(path);
            if (p.path.isEmpty() || seen.contains(p.path))
                continue;
            seen.insert(p.path);
            QIcon icon(p.path + "/Thumbnail.png");
            if (!QFileInfo(p.path + "/Thumbnail.png").isFile())
                icon = windowIcon();
            auto row = new QListWidgetItem(icon, p.name + "\n" + (p.version.isEmpty() ? "Legacy" : p.version),
                                           projects);
            row->setData(Qt::UserRole, p.path);
            row->setToolTip(p.path);
            row->setHidden(!p.name.contains(search->text(), Qt::CaseInsensitive));
            if (select == p.path)
                projects->setCurrentItem(row);
        }
    }
    void loadAssets(QJsonObject doc) {
        if (doc["schema"] != 1 || !doc["packages"].isArray()) {
            status->setText("Invalid asset catalog");
            return;
        }
        assets->clear();
        for (auto v : doc["packages"].toArray()) {
            auto p = v.toObject();
            if (p["kind"] == "assets" && p["engine"] == installed->currentText() &&
                p["hosts"].toArray().contains(host()) && p["dependencies"].toArray().isEmpty())
                assets->addItem(p["name"].toString() + "   " + label(p), p);
        }
        if (!assets->count())
            description->setText("No compatible assets in this catalog.");
    }
    void addAssets(bool offline) {
        auto p = assets->currentData().toJsonObject();
        auto project = readProject(selectedProject());
        if (p.isEmpty() || project.path.isEmpty()) {
            error("Select a project and a compatible package first.");
            return;
        }
        engine = installed->currentText();
        if (!project.version.isEmpty() &&
            project.version.section('.', 0, 1) != installed->currentData().toString()) {
            error("Select an engine matching the project's major.minor version.");
            return;
        }
        QString zip;
        if (offline) {
            zip = QFileDialog::getOpenFileName(this, "Asset archive", {}, "Archive (*.zip)");
            if (zip.isEmpty())
                return;
        } else if (!p["url"].toString().startsWith(
                       "https://github.com/VLPLAY-Games/zephyra-assets/releases/download/")) {
            error("Unknown asset source");
            return;
        }
        if (QMessageBox::question(this, "Install into project",
                                  label(p) + "\n" + project.path + "\nEngine " + engine + "\n" +
                                      p["license"].toString()) != QMessageBox::Yes)
            return;
        destination = project.path;
        queue = {p};
        busy = true;
        controls->setEnabled(false);
        if (offline)
            activate(zip);
        else
            next();
    }

  public:
    Hub(QString target) : requested(target) {
        setWindowTitle("Zephyra Hub " HUB_VERSION);
        setWindowIcon(QIcon(qApp->applicationDirPath() + "/icon.png"));
        resize(1060, 730);
        setStyleSheet(R"(
QWidget{background:#141415;color:#efeff1;font:14px 'Segoe UI','DejaVu Sans'}
QLabel#brand{font-size:20px;font-weight:bold}
QTabWidget::pane{border:0;border-top:1px solid #383839}
QTabBar::tab{padding:14px 24px;color:#aaa;border-bottom:3px solid transparent}
QTabBar::tab:selected{color:white;background:#232325;border-bottom-color:#ffc33b}
QPushButton,QComboBox,QLineEdit{padding:9px 14px;background:#29292c;border:0;border-radius:4px}
QPushButton:hover{background:#404044}
QPushButton#primary{background:#ffc33b;color:#121215;font-weight:bold}
QPushButton#primary:hover{background:#ffda80}
QListWidget{selection-color:#fff;border:0;padding:6px}
QListWidget::item{color:#efeff1;padding:10px;background:#212124;border:1px solid #303034;border-radius:5px}
QListWidget::item:selected{color:#fff;border-color:#ffc33b;background:#353536}
QProgressBar{border:0;background:#272728;max-height:5px}QProgressBar::chunk{background:#ffc33b}
)");
        auto layout = new QVBoxLayout(this);
        layout->addWidget(controls);
        auto outer = new QVBoxLayout(controls);
        outer->setSpacing(16);
        auto bar = new QHBoxLayout;
        outer->addLayout(bar);
        auto logo = new QLabel;
        logo->setPixmap(windowIcon().pixmap(42, 42));
        bar->addWidget(logo);
        auto title = new QLabel("Zephyra");
        title->setObjectName("brand");
        bar->addWidget(title);
        bar->addStretch();
        auto language = new QComboBox;
        language->addItems({"English", "Русский", "日本語"});
        bar->addWidget(language);
        auto button = [this](QBoxLayout *row, QString name, auto fn, bool primary = false) {
            auto b = new QPushButton(name);
            if (primary)
                b->setObjectName("primary");
            row->addWidget(b);
            connect(b, &QPushButton::clicked, this, fn);
        };
        button(bar, "Open local catalog", [this] {
            auto name = QFileDialog::getOpenFileName(this, "Trusted package catalog", {}, "Catalog (*.json)");
            QFile f(name);
            if (!name.isEmpty() && f.open(QIODevice::ReadOnly)) {
                QSettings().setValue("catalog", name);
                load(f.read(2097152), QFileInfo(f).absolutePath());
            }
        });
        bar->addWidget(installed);
        button(bar, "Launch editor", [this] { launch({}); }, true);
        outer->addWidget(pages, 1);
        auto page = [this](QString name) {
            auto w = new QWidget;
            pages->addTab(w, name);
            auto column = new QVBoxLayout(w);
            column->setSpacing(14);
            return column;
        };
        auto library = page("Library");
        auto plugins = page("Engines & Plugins");
        auto store = page("Assets");
        auto settings = page("Updates");
        auto engines = new QHBoxLayout;
        library->addLayout(engines);
        engines->addWidget(new QLabel("ENGINE VERSIONS"));
        engines->addStretch();
        button(engines, "+   Install engine", [this] { pages->setCurrentIndex(1); }, true);
        installed->setPlaceholderText("Select engine");
        auto versions = new QListWidget;
        versions->setMovement(QListView::Static);
        versions->setViewMode(QListView::IconMode);
        versions->setIconSize({48, 48});
        versions->setSpacing(5);
        versions->setFixedHeight(125);
        library->addWidget(versions);
        auto sync = [this, versions] {
            if (versions->count() == installed->count() && installed->currentIndex() >= 0 &&
                versions->item(installed->currentIndex())->text() == installed->currentText()) {
                versions->setCurrentRow(installed->currentIndex());
                return;
            }
            versions->clear();
            for (int i = 0; i < installed->count(); ++i)
                new QListWidgetItem(windowIcon(), installed->itemText(i), versions);
            versions->setCurrentRow(installed->currentIndex());
        };
        connect(installed, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, sync] {
            sync();
            options();
            if (installed->currentIndex() >= 0)
                loadAssets(readJson(QFileInfo(editor(installed->currentData().toString())).absolutePath() +
                                    "/assets/catalog/index.json"));
            else
                assets->clear();
        });
        connect(installed->model(), &QAbstractItemModel::rowsInserted, this, [sync] { sync(); });
        connect(versions, &QListWidget::itemClicked, this,
                [this, versions](QListWidgetItem *it) { installed->setCurrentIndex(versions->row(it)); });
        auto tools = new QHBoxLayout;
        library->addLayout(tools);
        tools->addWidget(new QLabel("MY PROJECTS"));
        tools->addStretch();
        search->setPlaceholderText("Search projects");
        tools->addWidget(search);
        button(tools, "Add project", [this] {
            auto file = QFileDialog::getOpenFileName(this, "Select project", {}, "Projects (*.zproject)");
            if (file.isEmpty())
                return;
            auto path = QFileInfo(file).canonicalPath();
            auto list = QSettings().value("projects").toStringList();
            if (!list.contains(path)) {
                list << path;
                QSettings().setValue("projects", list);
            }
            search->clear();
            reloadProjects(path);
        });
        auto open = [this] {
            if (!selectedProject().isEmpty())
                launch({selectedProject()});
        };
        button(tools, "Open project", open);
        projects->setViewMode(QListView::IconMode);
        projects->setMovement(QListView::Static);
        projects->setResizeMode(QListView::Adjust);
        projects->setIconSize({88, 88});
        projects->setGridSize({165, 160});
        projects->setSpacing(6);
        library->addWidget(projects, 1);
        connect(projects, &QListWidget::itemDoubleClicked, this, open);
        connect(search, &QLineEdit::textChanged, this, [this] { reloadProjects(); });
        connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState s) {
            if (s == Qt::ApplicationActive && !busy && pages->currentIndex() == 0)
                reloadProjects();
        });
        reloadProjects();
        plugins->addWidget(
            new QLabel("AVAILABLE ENGINES    /    Select optional plugins before installation"));
        plugins->addWidget(available);
        plugins->addWidget(extras);
        auto actions = new QHBoxLayout;
        plugins->addLayout(actions);
        button(actions, "Install / Update", [this] { plan("engine"); }, true);
        button(actions, "Install plugins for selected engine", [this] { plan("toolchain"); });
        button(actions, "Roll back", [this] { manage(true); });
        button(actions, "Remove engine", [this] { manage(false); });
        auto targetLabel = new QLabel;
        targetLabel->setTextFormat(Qt::PlainText);
        store->addWidget(targetLabel);
        store->addWidget(assets);
        preview->setAlignment(Qt::AlignCenter);
        store->addWidget(preview, 1);
        description->setWordWrap(true);
        description->setTextFormat(Qt::PlainText);
        store->addWidget(description);
        connect(assets, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] {
            auto p = assets->currentData().toJsonObject();
            description->setText(p["description"].toString() + "\n" + p["license"].toString());
            preview->clear();
            auto id = p["id"].toString();
            if (QRegularExpression("^[a-zA-Z0-9_.-]+$").match(id).hasMatch()) {
                QPixmap image(QFileInfo(editor(installed->currentData().toString())).absolutePath() +
                              "/assets/catalog/" + id + ".png");
                if (!image.isNull())
                    preview->setPixmap(image.scaled(320, 210, Qt::KeepAspectRatio, Qt::SmoothTransformation));
            }
        });
        connect(pages, &QTabWidget::currentChanged, this, [this, targetLabel](int) {
            targetLabel->setText(selectedProject().isEmpty() ? "Select a project in Library"
                                                             : selectedProject());
        });
        auto purchases = new QHBoxLayout;
        store->addLayout(purchases);
        button(purchases, "Refresh assets", [this] {
            cancelInstall = false;
            download(pagesAssets, 2097152, true);
        });
        button(purchases, "Install local ZIP", [this] { addAssets(true); });
        button(purchases, "Install into project", [this] { addAssets(false); }, true);
        settings->addWidget(new QLabel("Zephyra Hub " HUB_VERSION "    /    " + host()));
        button(settings, "Refresh online",
               [this] { download("https://vlplay-games.github.io/zephyra-hub/index.json", 2097152, true); });
        button(settings, "Update Hub", [this] { plan("hub"); });
        settings->addStretch();
        if (!target.isEmpty())
            pages->setCurrentIndex(1);
        connect(available, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { options(); });
        status->setTextFormat(Qt::PlainText);
        status->setWordWrap(true);
        progress->setTextVisible(false);
        layout->addWidget(progress);
        auto footer = new QHBoxLayout;
        layout->addLayout(footer);
        footer->addWidget(status, 1);
        button(footer, "Retry remaining", [this] {
            if (!queue.empty() && !busy) {
                busy = true;
                controls->setEnabled(false);
                next();
            }
        });
        auto cancel = new QPushButton("Cancel");
        footer->addWidget(cancel);
        connect(cancel, &QPushButton::clicked, this, [this] {
            cancelInstall = true;
            if (active)
                active->abort();
        });
        connect(&poll, &QTimer::timeout, this, [this] { completed(); });
        refresh();
        auto translate = [this](int lang) {
            for (auto *b : findChildren<QPushButton *>()) {
                if (!b->property("key").isValid()) b->setProperty("key", b->text());
                b->setText(translated(b->property("key").toString(), lang));
            }
            for (int i = 0; i < pages->count(); ++i) {
                auto w = pages->widget(i);
                if (!w->property("key").isValid()) w->setProperty("key", pages->tabText(i));
                pages->setTabText(i, translated(w->property("key").toString(), lang));
            }
            for (auto *l : findChildren<QLabel *>()) {
                if (!l->property("key").isValid() && translated(l->text(), 1) != l->text())
                    l->setProperty("key", l->text());
                if (l->property("key").isValid()) l->setText(translated(l->property("key").toString(), lang));
            }
        };
        int lang = QSettings().value("language", 0).toInt();
        if (lang < 0 || lang > 2) lang = 0;
        language->setCurrentIndex(lang);
        translate(lang);
        connect(language, qOverload<int>(&QComboBox::currentIndexChanged), this, [translate](int i) {
            QSettings().setValue("language", i);
            translate(i);
        });
        auto local = QSettings().value("catalog", qApp->applicationDirPath() + "/index.json").toString();
        QFile f(local);
        if (!local.isEmpty() && f.open(QIODevice::ReadOnly))
            load(f.read(2097152), QFileInfo(f).absolutePath());
    }
    void launch(QStringList args) {
        if (installed->currentIndex() < 0) {
            error("Install an engine in Engines & Plugins first.");
            return;
        }
        if (!args.empty()) {
            auto key =
                "projectEngines/" +
                QString::fromLatin1(
                    QCryptographicHash::hash(args.first().toUtf8(), QCryptographicHash::Sha256).toHex());
            auto previous = QSettings().value(key).toString();
            if (previous.isEmpty())
                previous = readProject(args.first()).version.section('.', 0, 1);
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
