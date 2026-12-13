// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <QMessageBox>

inline void configureRemoveConfirmation(QMessageBox &dialog, bool viaDeleteKey)
{
	dialog.setDefaultButton(viaDeleteKey ? QMessageBox::Yes : QMessageBox::No);
	dialog.setEscapeButton(QMessageBox::No);
}
