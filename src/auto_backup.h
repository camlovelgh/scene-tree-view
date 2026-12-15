#pragma once
#include "tree_store.h"
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCryptographicHash>

namespace sj_layout {
inline QString folder(const QString &base, const QString &name)
{
    if (base.isEmpty() || name.isEmpty()) return {};
    return QDir(base).filePath(QString::fromLatin1(QCryptographicHash::hash(name.toUtf8(), QCryptographicHash::Sha256).toHex()));
}
inline QByteArray read(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > 8388608) return {};
    const auto bytes = f.read(8388609);
    return f.error() == QFileDevice::NoError && bytes.size() <= 8388608 ? bytes : QByteArray();
}
inline bool decode(const QByteArray &bytes, const QString &name, const std::vector<LiveCanvas> &live, TreeStore &target)
{
    const auto doc = QJsonDocument::fromJson(bytes).object();
    if (doc["format"] != "scene-tree-view-layout" || doc["version"].toInt() != 1 ||
        doc["collection"].toString() != name || !doc["layout"].isObject()) return false;
    const auto json = QString::fromUtf8(QJsonDocument(doc["layout"].toObject()).toJson(QJsonDocument::Compact));
    return TreeStore::validLayout(json, &live, true) && target.restoreLayout(json, live);
}
inline bool write(const QString &path, const QByteArray &bytes)
{
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}
inline bool save(const QString &dir, const QString &name, const QString &layout, const std::vector<LiveCanvas> &live)
{
    if (dir.isEmpty() || live.empty() || !QDir().mkpath(dir)) return false;
    const QJsonObject doc{{"format","scene-tree-view-layout"},{"version",1},{"collection",name},
                          {"layout",QJsonDocument::fromJson(layout.toUtf8()).object()}};
    const auto bytes = QJsonDocument(doc).toJson(QJsonDocument::Compact);
    TreeStore check;
    if (bytes.size() > 8388608 || !decode(bytes, name, live, check)) return false;
    const auto path = dir + "/latest.json";
    const auto old = read(path);
    if (old == bytes) return true;
    if (decode(old, name, live, check) && !write(dir + "/previous.json",old)) return false;
    return write(path,bytes);
}
inline bool recover(const QString &dir, const QString &name, const std::vector<LiveCanvas> &live, TreeStore &target)
{
    return !dir.isEmpty() && (decode(read(dir + "/latest.json"),name,live,target) ||
                             decode(read(dir + "/previous.json"),name,live,target));
}
}
