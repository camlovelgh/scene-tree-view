// SPDX-License-Identifier: GPL-2.0-or-later
#include "../src/remove_confirmation.h"
#include <QApplication>
#include <QKeyEvent>
#include <QTimer>

int main(int argc, char **argv)
{
	QApplication app(argc, argv);
	for (bool keyboard : {false, true}) {
		for (auto key : {Qt::Key_Return, Qt::Key_Enter, Qt::Key_Escape}) {
			QMessageBox dialog(QMessageBox::Question, "Remove", "Confirm?",
					   QMessageBox::Yes | QMessageBox::No);
			configureRemoveConfirmation(dialog, keyboard);
			QTimer::singleShot(0, &dialog, [&] {
				QKeyEvent event(QEvent::KeyPress, key, Qt::NoModifier);
				QApplication::sendEvent(&dialog, &event);
			});
			QTimer::singleShot(1500, &dialog, [&] { dialog.done(-1); });
			if (dialog.exec() != (keyboard && key != Qt::Key_Escape ? QMessageBox::Yes : QMessageBox::No))
				return 1;
		}
	}
	return 0;
}
