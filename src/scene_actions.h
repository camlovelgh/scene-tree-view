// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QString>
#include <obs.hpp>

class QWidget;

namespace SceneActions {
// Call on the OBS frontend thread. The returned scene holds a strong reference.
OBSScene getScene(const QString &uuid);

// Add and duplicate return the new UUID, or an empty string on cancellation or failure.
QString add(QWidget *parent);
QString duplicate(QWidget *parent, const QString &uuid);
bool rename(const QString &uuid, const QString &expectedName, const QString &name);
void remove(QWidget *parent, const QString &uuid, bool viaDeleteKey);
} // namespace SceneActions
