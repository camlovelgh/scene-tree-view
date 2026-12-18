// Copyright (C) 2026 rockbenben <rockbenben@users.noreply.github.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once
#include "projection.h"
#include "tree_store.h"
#include <QObject>
#include <QTimer>
#include <QPointer>
#include <cstdint>
#include <functional>
#include <vector>
#include <obs-frontend-api.h>

class QAbstractItemModel;

struct SceneSourceItem {
	int64_t id = 0;
	QString name;
	QString sourceUuid;
	QString sourceId;
	bool visible = true;
	bool locked = false;
	bool selected = false;
	bool isGroup = false;
	std::vector<SceneSourceItem> children;
};

class ObsBridge : public QObject {
	Q_OBJECT
public:
	static ObsBridge *get();
	static void create();
	static void destroy();

	TreeStore store;
	static QString backupFolder();

	std::vector<LiveCanvas> liveCanvases() const;
	QString currentSceneUuid() const; // program
	QString currentPreviewUuid() const;
	QString activeTargetSceneUuid() const;
	QString sceneNameByUuid(const QString &uuid) const;
	std::vector<SceneSourceItem> sceneSources(const QString &sceneUuid) const;
	void setSceneItemVisible(const QString &sceneUuid, int64_t itemId, bool visible);
	void setSceneItemLocked(const QString &sceneUuid, int64_t itemId, bool locked);
	void selectSceneItem(const QString &sceneUuid, int64_t itemId, bool solo = true);
	void watchSceneSources(const QString &sceneUuid);

	bool applyTreeOp(const char *undoName, const std::function<bool()> &op);
	void silentTreeOp(const std::function<void()> &op);

	void switchToScene(const QString &uuid);
	void syncBuiltinDockScroll(const char *dockObjectName, const char *viewObjectName, int value, int maximum) const;
	void markDirty();
	void refreshMultiview();
	bool sceneOperationsReady() const { return scenesReady_; }
	quint64 collectionGeneration() const { return collectionGeneration_; }

	bool option(const char *key, bool def) const;
	void setOption(const char *key, bool v);

signals:
	void needsRebuild();
	void sceneLabelChanged(QString uuid);
	void sceneStateChanged();
	void sceneCollectionInvalidated();
	void sourcesChanged(const QString &sceneUuid);

private:
	ObsBridge();
	~ObsBridge() override;
	static void frontendEvent(enum obs_frontend_event event, void *ptr);
	static void frontendSaveLoad(obs_data_t *save_data, bool saving, void *ptr);
	static void sourceRenamed(void *ptr, calldata_t *cd);
	static void sceneSignalCb(void *ptr, calldata_t *cd);
	static void treeRestore(const char *data);
	void unwatchSceneSources();
	bool isMainCanvasScene(const QString &uuid) const;
	void watchNativeSceneOrder();
	void syncNativeSceneOrder();
	bool applyNativeSceneOrder(const std::vector<LiveCanvas> &live, const QStringList &order);
	QString damagedLayout_;
	bool scenesReady_ = false;
	quint64 collectionGeneration_ = 0;
	QTimer saveTimer_;
	QPointer<QAbstractItemModel> nativeSceneModel_;
	QStringList lastNativeOrder_;
	bool writingNativeOrder_ = false;
	bool nativeOrderUpdateQueued_ = false;
	QString watchedSceneUuid_;
};
