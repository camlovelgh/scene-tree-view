// Copyright (C) 2026 rockbenben <rockbenben@users.noreply.github.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once
#include "obs_bridge.h"
#include <QStandardItemModel>
#include <QTreeView>
#include <QWidget>

class QLabel;
class QLineEdit;
class QSortFilterProxyModel;

class SourceDock : public QWidget {
	Q_OBJECT
public:
	SourceDock();
public slots:
	void rebuild();
	void setTargetScene(const QString &sceneUuid);
private slots:
	void onSceneStateChanged();
	void onSourcesChanged(const QString &sceneUuid);
	void onContextMenu(const QPoint &pos);

private:
	void appendItems(QStandardItem *parent, const std::vector<SceneSourceItem> &items);
	QLabel *sceneLabel_ = nullptr;
	QLineEdit *search_ = nullptr;
	QTreeView *view_ = nullptr;
	QStandardItemModel *model_ = nullptr;
	QSortFilterProxyModel *proxy_ = nullptr;
	QString targetSceneUuid_;
	bool rebuilding_ = false;
};
