#pragma once
#include <QtCore>
#include <atomic>
QString branch(QString version);
QString host();
QString binary(QString name);
QString slot(QString root, QJsonObject item, QString engine);
QList<QJsonObject> resolve(QJsonArray catalog, QStringList ids, QString engine);
void unpack(QString file, QString stage, qint64 limit, const std::atomic<bool> *cancel = nullptr);
void swapInstall(QString source, QString dest);
void install(QString file, QJsonObject item, QString dest, const std::atomic<bool> *cancel = nullptr);
struct Project {
    QString path, name, version;
};
Project readProject(QString path);
QStringList recentPaths();
void installAssets(QString file, QJsonObject item, QString project, QString engine,
                   const std::atomic<bool> *cancel = nullptr);
