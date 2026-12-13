// SPDX-License-Identifier: GPL-2.0-or-later

#include "scene_actions.h"
#include "remove_confirmation.h"
#include "obs_bridge.h"

#include <QInputDialog>
#include <QMessageBox>
#include <QPointer>
#include <obs-module.h>

namespace {
QString obsText(const char *key)
{
	return QString::fromUtf8(obs_frontend_get_locale_string(key));
}

bool sceneOperationsAllowed()
{
	const auto *bridge = ObsBridge::get();
	return bridge && bridge->sceneOperationsReady() && !bridge->option("LayoutLocked", false);
}

class CollectionGuard {
public:
	CollectionGuard() : bridge_(ObsBridge::get()), generation_(bridge_ ? bridge_->collectionGeneration() : 0) {}

	bool canCommit() const
	{
		return bridge_ && bridge_.data() == ObsBridge::get() && sceneOperationsAllowed() &&
		       bridge_->collectionGeneration() == generation_;
	}

private:
	const QPointer<ObsBridge> bridge_;
	const quint64 generation_;
};

struct NativeScenes {
	obs_frontend_source_list list = {};
	OBSCanvasAutoRelease main = obs_get_main_canvas();

	NativeScenes() { obs_frontend_get_scenes(&list); }
	~NativeScenes() { obs_frontend_source_list_free(&list); }
	NativeScenes(const NativeScenes &) = delete;
	NativeScenes &operator=(const NativeScenes &) = delete;

	bool isLiveMainScene(obs_source_t *source) const
	{
		if (!main || obs_source_removed(source) || !obs_scene_from_source(source))
			return false;
		const OBSCanvasAutoRelease canvas = obs_source_get_canvas(source);
		return !canvas || canvas.Get() == main.Get();
	}
};

QString sceneUuid(obs_scene_t *scene)
{
	const auto *source = obs_scene_get_source(scene);
	return source ? QString::fromUtf8(obs_source_get_uuid(source)) : QString();
}

QString sceneName(obs_scene_t *scene)
{
	const auto *source = obs_scene_get_source(scene);
	return source ? QString::fromUtf8(obs_source_get_name(source)) : QString();
}

bool nameInUse(const QString &name, const QString &renamingUuid = {})
{
	const OBSSourceAutoRelease source = obs_get_source_by_name(name.toUtf8().constData());
	return source && (renamingUuid.isEmpty() || QString::fromUtf8(obs_source_get_uuid(source)) != renamingUuid);
}

QString nextName(const QString &numberFormat, const QString &prefix = {})
{
	// Format the suffix on its own to preserve placeholders in existing scene names.
	for (int number = 2;; ++number) {
		const QString name = prefix + numberFormat.arg(number);
		if (!nameInUse(name))
			return name;
	}
}

QString promptName(QWidget *parent, const CollectionGuard &guard, const QString &title, QString name,
		   const QString &renamingUuid = {})
{
	const QPointer<QWidget> owner(parent);
	while (guard.canCommit() && (!parent || owner)) {
		bool accepted = false;
		name = QInputDialog::getText(owner, title, obsText("Basic.Main.AddSceneDlg.Text"), QLineEdit::Normal,
					     name, &accepted)
			       .trimmed();
		if (!accepted || (parent && !owner) || !guard.canCommit())
			return {};

		if (name.isEmpty() || name.contains(QChar::Null)) {
			QMessageBox::warning(owner, obsText("NoNameEntered.Title"), obsText("NoNameEntered.Text"));
		} else if (nameInUse(name, renamingUuid)) {
			QMessageBox::warning(owner, obsText("NameExists.Title"), obsText("NameExists.Text"));
		} else {
			return name;
		}
	}
	return {};
}

QString removalBlockReason(obs_source_t *source)
{
	if (obs_frontend_streaming_active() || obs_frontend_recording_active() || obs_frontend_replay_buffer_active() ||
	    obs_frontend_virtualcam_active())
		return QString::fromUtf8(obs_module_text("SceneAnchor.RemoveActiveOutput"));

	const NativeScenes scenes;
	bool hasOtherScene = false;
	for (size_t i = 0; i < scenes.list.sources.num; ++i) {
		auto *other = scenes.list.sources.array[i];
		if (other != source && scenes.isLiveMainScene(other)) {
			hasOtherScene = true;
			break;
		}
	}
	if (!hasOtherScene)
		return obsText("FinalScene.Text");

	const OBSSourceAutoRelease program = obs_frontend_get_current_scene();
	if (program == source)
		return QString::fromUtf8(obs_module_text("SceneAnchor.RemoveActiveScene"));
	return {};
}
} // namespace

namespace SceneActions {
OBSScene getScene(const QString &uuid)
{
	if (uuid.isEmpty())
		return {};

	const NativeScenes scenes;
	for (size_t i = 0; i < scenes.list.sources.num; ++i) {
		auto *source = scenes.list.sources.array[i];
		if (QString::fromUtf8(obs_source_get_uuid(source)) == uuid && scenes.isLiveMainScene(source))
			return OBSScene(obs_scene_from_source(source));
	}
	return {};
}

QString add(QWidget *parent)
{
	const CollectionGuard guard;
	if (!guard.canCommit())
		return {};

	const QString name = promptName(parent, guard, obsText("Basic.Main.AddSceneDlg.Title"),
					nextName(obsText("Basic.Main.DefaultSceneName.Text")));
	if (name.isEmpty())
		return {};

	const OBSSceneAutoRelease scene = obs_scene_create(name.toUtf8().constData());
	return sceneUuid(scene);
}

QString duplicate(QWidget *parent, const QString &uuid)
{
	const CollectionGuard guard;
	if (!guard.canCommit())
		return {};

	const QString targetUuid = uuid;
	const QString originalName = sceneName(getScene(targetUuid));
	if (originalName.isEmpty())
		return {};

	const QString name =
		promptName(parent, guard, obsText("Duplicate"), nextName(QStringLiteral(" %1"), originalName));
	if (name.isEmpty())
		return {};

	const OBSScene original = getScene(targetUuid);
	if (!original || !guard.canCommit())
		return {};

	const OBSSceneAutoRelease scene = obs_scene_duplicate(original, name.toUtf8().constData(), OBS_SCENE_DUP_REFS);
	return sceneUuid(scene);
}

bool rename(const QString &uuid, const QString &expectedName, const QString &name)
{
	const CollectionGuard guard;
	if (!guard.canCommit() || name.isEmpty() || name.contains(QChar::Null) || name == expectedName)
		return false;

	const OBSScene scene = getScene(uuid);
	if (!scene || sceneName(scene) != expectedName || nameInUse(name, uuid) || !guard.canCommit())
		return false;

	obs_source_set_name(obs_scene_get_source(scene), name.toUtf8().constData());
	return sceneName(scene) == name;
}

void remove(QWidget *parent, const QString &uuid, bool viaDeleteKey)
{
	const CollectionGuard guard;
	if (!guard.canCommit())
		return;

	const QString targetUuid = uuid;
	QString confirmedName;
	QString blocked;
	OBSWeakSource confirmedSource;
	{
		const OBSScene scene = getScene(targetUuid);
		if (!scene)
			return;

		auto *source = obs_scene_get_source(scene);
		blocked = removalBlockReason(source);
		confirmedName = sceneName(scene);
		confirmedSource = OBSGetWeakRef(source);
	}

	const QString title = obsText("ConfirmRemove.Title");
	if (!blocked.isEmpty()) {
		QMessageBox::warning(parent, title, blocked);
		return;
	}

	const QPointer<QMessageBox> dialog =
		new QMessageBox(QMessageBox::Question, title, QString(), QMessageBox::Yes | QMessageBox::No, parent);
	dialog->setTextFormat(Qt::PlainText);
	dialog->setText(obsText("ConfirmRemove.Text").arg(confirmedName));
	configureRemoveConfirmation(*dialog, viaDeleteKey);
	const int answer = dialog->exec();
	delete dialog.data();
	if (answer != QMessageBox::Yes || !guard.canCommit())
		return;

	const OBSScene scene = getScene(targetUuid);
	if (!scene || sceneName(scene) != confirmedName)
		return;

	auto *source = obs_scene_get_source(scene);
	if (OBSGetWeakRef(source).Get() != confirmedSource.Get() || !removalBlockReason(source).isEmpty())
		return;

	obs_source_remove(source);
	// Match OBS's deletion of scene items that reference the removed scene.
	obs_enum_scenes(
		[](void *, obs_source_t *remaining) {
			if (auto *scene = obs_scene_from_source(remaining))
				obs_scene_prune_sources(scene);
			return true;
		},
		nullptr);
}
} // namespace SceneActions
