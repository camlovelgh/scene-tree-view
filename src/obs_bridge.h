// Copyright (C) 2026 rockbenben <rockbenben@users.noreply.github.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once
#include "projection.h"
#include "tree_store.h"
#include <QObject>
#include <QTimer>
#include <QPointer>
#include <functional>
#include <obs-frontend-api.h>

class QAbstractItemModel;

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

	bool applyTreeOp(const char *undoName, const std::function<bool()> &op);
	void silentTreeOp(const std::function<void()> &op);

	void switchToScene(const QString &uuid);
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

private:
	ObsBridge();
	~ObsBridge() override;
	static void frontendEvent(enum obs_frontend_event event, void *ptr);
	static void frontendSaveLoad(obs_data_t *save_data, bool saving, void *ptr);
	static void sourceRenamed(void *ptr, calldata_t *cd);
	static void treeRestore(const char *data);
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
};
