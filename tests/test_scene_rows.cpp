// SPDX-License-Identifier: GPL-2.0-or-later
#include "../src/scene_row_delegate.h"
#include <QApplication>
#include <QStandardItemModel>
#include <QTreeView>

int main(int argc, char **argv)
{
	QApplication app(argc, argv);
	QTreeView tree;
	QStandardItemModel model;
	model.appendRow(new QStandardItem("Folder"));
	model.appendRow(new QStandardItem("Scene"));
	tree.setModel(&model);
	tree.setUniformRowHeights(true);
	tree.setHeaderHidden(true);
	auto *list = new QListWidget(&tree);
	list->setStyleSheet("QListWidget::item { padding: 5px; border: 1px solid transparent; }");
	list->addItems({"Scene A", "Scene B"});
	tree.setItemDelegate(new SceneRowDelegate(list, &tree));
	auto pitch = [&] {
		tree.doItemsLayout();
		return tree.visualRect(model.index(1, 0)).top() - tree.visualRect(model.index(0, 0)).top();
	};
	for (int spacing : {0, 2}) {
		list->setSpacing(spacing);
		list->doItemsLayout();
		const int expected =
			list->visualItemRect(list->item(1)).top() - list->visualItemRect(list->item(0)).top();
		if (pitch() != expected)
			return 1;
	}
	list->setViewMode(QListView::IconMode);
	list->setGridSize(QSize(130, 90));
	const int fallback = tree.fontMetrics().height() + 12;
	if (pitch() != fallback)
		return 2;
	delete list;
	return pitch() == fallback ? 0 : 3;
}
