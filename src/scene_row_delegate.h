// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QListWidget>
#include <QPointer>
#include <QStyledItemDelegate>

class SceneRowDelegate final : public QStyledItemDelegate {
	QPointer<QListWidget> scenes_;

public:
	SceneRowDelegate(QListWidget *scenes, QObject *parent) : QStyledItemDelegate(parent), scenes_(scenes) {}

	QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
	{
		QSize size = QStyledItemDelegate::sizeHint(option, index);
		// The tree uses uniform row heights. Never copy the height of an OBS grid tile.
		int height = 0;
		if (scenes_ && scenes_->viewMode() == QListView::ListMode && scenes_->count() > 0)
			height = scenes_->sizeHintForRow(0) + 2 * scenes_->spacing();
		if (height <= 0)
			height = option.fontMetrics.height() + 12;
		size.setHeight(qMax(size.height(), height));
		return size;
	}
};
