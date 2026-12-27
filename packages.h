#pragma once
#include <QtCore>
QString branch(QString version);
QString host();
QString binary(QString name);
QString slot(QString root, QJsonObject item, QString engine);
QList<QJsonObject> resolve(QJsonArray catalog, QStringList ids, QString engine);
void unpack(QString file, QString stage, qint64 limit);
void swapInstall(QString source, QString dest);
void install(QString file, QJsonObject item, QString dest);
