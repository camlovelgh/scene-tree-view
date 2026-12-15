// Copyright (C) 2026 rockbenben <rockbenben@users.noreply.github.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once
#include "projection.h"
#include "scene_tools.h"
#include <QStandardItemModel>
#include <QHash>
#include <QPersistentModelIndex>
#include <QTreeView>
#include <QWidget>

class QLabel;
class QHBoxLayout;
class QToolButton;
class QMimeData;

enum AnchorRoles {
	RoleKind = Qt::UserRole + 1, // int(RowPlan::Kind)
	RoleUuid,                    // QString
	RolePath,                    // QVariantList<int>
	RoleCanvas,                  // QString
	RolePlaced,                  // bool
	RoleColor,
	RoleHasKids,
	RoleActiveScene,
	RoleProgramScene,
	RoleContainsProgram,
	RoleCollectionGeneration,
};

class AnchorModel : public QStandardItemModel {
	Q_OBJECT
public:
	using QStandardItemModel::QStandardItemModel;
	bool setData(const QModelIndex &index, const QVariant &value, int role = Qt::EditRole) override;
	QStringList mimeTypes() const override;
	QMimeData *mimeData(const QModelIndexList &indexes) const override;
	bool canDropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column,
			     const QModelIndex &parent) const override;
	bool dropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column,
			  const QModelIndex &parent) override;
	Qt::DropActions supportedDropActions() const override;
};

class TreeDock : public QWidget {
	Q_OBJECT
public:
	TreeDock();
public slots:
	void rebuild();
private slots:
	void onSceneStateChanged();
	void onContextMenu(const QPoint &pos);

private:
	QStandardItem *itemAtSourceIndex(const QModelIndex &index) const;
	NodePath pathOfItem(const QStandardItem *it) const;
	void resizeEvent(QResizeEvent *e) override;
	void updateHintCap();
	void updateLayoutLock();
	void updateRemoveButton();
	void moveSelection(int direction);
	void moveRow(const QString &canvas, const NodePath &path, int command);
	void addSceneAt(const QModelIndex &index, bool duplicate = false);
	void removeCurrent(bool viaDeleteKey);
	void renameCurrent();
	void removeFolders(const QModelIndex &contextIndex = QModelIndex());
	void findProgramScene();
	void backupLayout();
	void restoreLayout();
	bool hintWanted_ = false;
	QModelIndex findFolderIndex(const QString &canvas, const NodePath &path) const;
	SceneTools sceneTools_;
	QLabel *hint_ = nullptr;
	QTreeView *view_ = nullptr;
	AnchorModel *model_ = nullptr;
	QMultiHash<QString, QPersistentModelIndex> sceneRowsByUuid_;
	QToolButton *btnAddScene_ = nullptr;
	QToolButton *btnFilters_ = nullptr;
	QToolButton *btnAddFolder_ = nullptr, *btnRemove_ = nullptr;
	QToolButton *btnLayoutLock_ = nullptr;
	QToolButton *btnUp_ = nullptr, *btnDown_ = nullptr, *btnReset_ = nullptr;
	QToolButton *btnFindProgram_ = nullptr, *btnBackup_ = nullptr, *btnRestore_ = nullptr;
	bool rebuilding_ = false;
	QString activeSceneUuid_, lastProgram_;
	QString pendingRenameCanvas_;
	NodePath pendingRenamePath_;
	QString pendingRenameName_;
	bool hasPendingRename_ = false;
};
