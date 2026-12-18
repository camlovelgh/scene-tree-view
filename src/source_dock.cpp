// Copyright (C) 2026 rockbenben <rockbenben@users.noreply.github.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "source_dock.h"
#include <QApplication>
#include <QClipboard>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QScrollBar>
#include <QShortcut>
#include <QSortFilterProxyModel>
#include <QStyle>
#include <QVBoxLayout>
#include <obs-module.h>
#include <plugin-support.h>

namespace {
enum SourceRoles {
	RoleItemId = Qt::UserRole + 1,
	RoleSourceUuid,
	RoleLocked,
	RoleIsGroup,
};
} // namespace

SourceDock::SourceDock()
{
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(0, 0, 0, 0);
	lay->setSpacing(2);

	sceneLabel_ = new QLabel(this);
	sceneLabel_->setContentsMargins(6, 4, 6, 2);
	sceneLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	lay->addWidget(sceneLabel_);

	search_ = new QLineEdit(this);
	search_->setPlaceholderText(QString::fromUtf8(obs_module_text("SceneAnchor.SourcesSearch")));
	search_->setClearButtonEnabled(true);
	lay->addWidget(search_);

	auto *escClear = new QShortcut(QKeySequence(Qt::Key_Escape), search_);
	escClear->setContext(Qt::WidgetShortcut);
	connect(escClear, &QShortcut::activated, search_, &QLineEdit::clear);

	view_ = new QTreeView(this);
	model_ = new QStandardItemModel(this);
	proxy_ = new QSortFilterProxyModel(this);
	proxy_->setSourceModel(model_);
	proxy_->setFilterCaseSensitivity(Qt::CaseInsensitive);
	proxy_->setRecursiveFilteringEnabled(true);
	view_->setModel(proxy_);
	view_->setHeaderHidden(true);
	view_->setUniformRowHeights(true);
	view_->setSelectionMode(QAbstractItemView::SingleSelection);
	view_->setIndentation(16);
	view_->setEditTriggers(QAbstractItemView::NoEditTriggers);
	view_->setContextMenuPolicy(Qt::CustomContextMenu);
	lay->addWidget(view_, 1);

	auto *b = ObsBridge::get();
	connect(b, &ObsBridge::needsRebuild, this, &SourceDock::onSceneStateChanged, Qt::QueuedConnection);
	connect(b, &ObsBridge::sceneStateChanged, this, &SourceDock::onSceneStateChanged, Qt::QueuedConnection);
	connect(b, &ObsBridge::sourcesChanged, this, &SourceDock::onSourcesChanged, Qt::QueuedConnection);

	connect(search_, &QLineEdit::textChanged, this, [this](const QString &text) {
		proxy_->setFilterFixedString(text);
		if (!text.isEmpty())
			view_->expandAll();
	});

	connect(model_, &QStandardItemModel::itemChanged, this, [this](QStandardItem *it) {
		if (rebuilding_ || targetSceneUuid_.isEmpty())
			return;
		const qint64 itemId = it->data(RoleItemId).toLongLong();
		const bool visible = (it->checkState() == Qt::Checked);
		ObsBridge::get()->setSceneItemVisible(targetSceneUuid_, itemId, visible);
	});

	connect(view_, &QTreeView::clicked, this, [this](const QModelIndex &proxyIdx) {
		if (rebuilding_ || !proxyIdx.isValid() || targetSceneUuid_.isEmpty())
			return;
		QStandardItem *it = model_->itemFromIndex(proxy_->mapToSource(proxyIdx));
		if (!it)
			return;
		ObsBridge::get()->selectSceneItem(targetSceneUuid_, it->data(RoleItemId).toLongLong(), true);
	});

	connect(view_, &QTreeView::customContextMenuRequested, this, &SourceDock::onContextMenu);

	connect(view_->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int val) {
		if (rebuilding_)
			return;
		QScrollBar *bar = view_->verticalScrollBar();
		ObsBridge::get()->syncBuiltinDockScroll("sourcesDock", "sources", val, bar->maximum());
	});

	onSceneStateChanged();
}

void SourceDock::setTargetScene(const QString &sceneUuid)
{
	if (targetSceneUuid_ == sceneUuid && !sceneUuid.isEmpty())
		return;
	targetSceneUuid_ = sceneUuid;
	ObsBridge::get()->watchSceneSources(targetSceneUuid_);
	rebuild();
}

void SourceDock::onSceneStateChanged()
{
	const QString activeUuid = ObsBridge::get()->activeTargetSceneUuid();
	if (targetSceneUuid_ != activeUuid) {
		targetSceneUuid_ = activeUuid;
		ObsBridge::get()->watchSceneSources(targetSceneUuid_);
	}
	rebuild();
}

void SourceDock::onSourcesChanged(const QString &sceneUuid)
{
	if (sceneUuid == targetSceneUuid_)
		rebuild();
}

void SourceDock::appendItems(QStandardItem *parent, const std::vector<SceneSourceItem> &items)
{
	for (const auto &src : items) {
		QString label = src.name;
		if (src.locked)
			label += QStringLiteral(" [") + QString::fromUtf8(obs_module_text("SceneAnchor.Locked")) +
				 QStringLiteral("]");
		auto *it = new QStandardItem(label);
		it->setCheckable(true);
		it->setCheckState(src.visible ? Qt::Checked : Qt::Unchecked);
		it->setEditable(false);
		it->setData(QVariant::fromValue<qint64>(src.id), RoleItemId);
		it->setData(src.sourceUuid, RoleSourceUuid);
		it->setData(src.locked, RoleLocked);
		it->setData(src.isGroup, RoleIsGroup);
		if (src.isGroup)
			it->setIcon(style()->standardIcon(QStyle::SP_DirIcon));
		else
			it->setIcon(style()->standardIcon(QStyle::SP_FileIcon));

		if (parent)
			parent->appendRow(it);
		else
			model_->appendRow(it);

		if (!src.children.empty())
			appendItems(it, src.children);
	}
}

void SourceDock::rebuild()
{
	rebuilding_ = true;
	const int prevScroll = view_->verticalScrollBar()->value();

	auto *b = ObsBridge::get();
	if (targetSceneUuid_.isEmpty())
		targetSceneUuid_ = b->activeTargetSceneUuid();

	const QString sceneName = b->sceneNameByUuid(targetSceneUuid_);
	if (sceneName.isEmpty()) {
		sceneLabel_->setText(QString::fromUtf8(obs_module_text("SceneAnchor.SourcesNoScene")));
	} else {
		sceneLabel_->setText(
			QString::fromUtf8(obs_module_text("SceneAnchor.SourcesHeader")).arg(sceneName));
	}

	model_->clear();
	const auto items = b->sceneSources(targetSceneUuid_);
	appendItems(nullptr, items);

	if (!search_->text().isEmpty())
		view_->expandAll();

	view_->verticalScrollBar()->setValue(qMin(prevScroll, view_->verticalScrollBar()->maximum()));
	rebuilding_ = false;
}

void SourceDock::onContextMenu(const QPoint &pos)
{
	const QModelIndex proxyIdx = view_->indexAt(pos);
	if (!proxyIdx.isValid() || targetSceneUuid_.isEmpty())
		return;
	QStandardItem *it = model_->itemFromIndex(proxy_->mapToSource(proxyIdx));
	if (!it)
		return;

	const qint64 itemId = it->data(RoleItemId).toLongLong();
	const bool visible = (it->checkState() == Qt::Checked);
	const bool locked = it->data(RoleLocked).toBool();

	QMenu menu(this);
	QAction *actVis = menu.addAction(
		QString::fromUtf8(obs_module_text(visible ? "SceneAnchor.SourcesHide" : "SceneAnchor.SourcesShow")));
	connect(actVis, &QAction::triggered, this, [this, itemId, visible] {
		ObsBridge::get()->setSceneItemVisible(targetSceneUuid_, itemId, !visible);
	});

	QAction *actLock = menu.addAction(
		QString::fromUtf8(obs_module_text(locked ? "SceneAnchor.SourcesUnlock" : "SceneAnchor.SourcesLock")));
	connect(actLock, &QAction::triggered, this, [this, itemId, locked] {
		ObsBridge::get()->setSceneItemLocked(targetSceneUuid_, itemId, !locked);
	});

	menu.addSeparator();
	QAction *actCopy = menu.addAction(QString::fromUtf8(obs_module_text("SceneAnchor.CopyName")));
	connect(actCopy, &QAction::triggered, this, [it] { QApplication::clipboard()->setText(it->text()); });

	menu.exec(view_->viewport()->mapToGlobal(pos));
}
