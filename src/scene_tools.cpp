// SPDX-License-Identifier: GPL-2.0-or-later

#include "scene_tools.h"
#include "obs_bridge.h"

#include <QActionGroup>
#include <QByteArray>
#include <QGuiApplication>
#include <QMenu>
#include <QPointer>
#include <QScopeGuard>
#include <QScreen>
#include <QSpinBox>
#include <QWidgetAction>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <obs-frontend-api.h>

namespace {
constexpr char kTransition[] = "transition";
constexpr char kDuration[] = "transition_duration";
constexpr char kShowInMultiview[] = "show_in_multiview";
constexpr int kDefaultDuration = 300;
constexpr int kMinDuration = 50;
constexpr int kMaxDuration = 20000;

QString obsText(const char *key, const char *fallback)
{
	const char *text = obs_frontend_get_locale_string(key);
	return QString::fromUtf8(text && *text && std::strcmp(text, key) != 0 ? text : fallback);
}

OBSSourceAutoRelease resolveScene(const QString &uuid)
{
	const auto *bridge = ObsBridge::get();
	if (uuid.isEmpty() || !bridge || !bridge->sceneOperationsReady())
		return {};

	OBSSourceAutoRelease scene = obs_get_source_by_uuid(uuid.toUtf8().constData());
	if (!scene || obs_source_removed(scene) || !obs_source_is_scene(scene))
		return {};
	return scene;
}

bool sceneEditsAllowed(bool locked)
{
	const auto *bridge = ObsBridge::get();
	return !locked && bridge && bridge->sceneOperationsReady() && !bridge->option("LayoutLocked", false);
}

bool canPasteFilters(obs_source_t *scene, obs_source_t *copied)
{
	return scene && copied && scene != copied && !obs_source_removed(copied) && obs_source_filter_count(copied) > 0;
}

void restoreFilters(const char *json)
{
	const OBSDataAutoRelease data = obs_data_create_from_json(json);
	if (!data)
		return;
	const auto scene = resolveScene(QString::fromUtf8(obs_data_get_string(data, "uuid")));
	const OBSDataArrayAutoRelease filters = obs_data_get_array(data, "filters");
	if (scene && filters) {
		obs_source_restore_filters(scene, filters);
		ObsBridge::get()->markDirty();
	}
}

QByteArray filterSnapshot(const QString &uuid, obs_source_t *scene)
{
	const OBSDataArrayAutoRelease filters = obs_source_backup_filters(scene);
	if (!filters)
		return {};
	const OBSDataAutoRelease data = obs_data_create();
	obs_data_set_string(data, "uuid", uuid.toUtf8().constData());
	obs_data_set_array(data, "filters", filters);
	return QByteArray(obs_data_get_json(data));
}

void openSceneProjector(const QString &uuid, int monitor)
{
	const auto scene = resolveScene(uuid);
	if (!scene)
		return;

	// The public projector API looks up the name again in OBS.
	const QByteArray name(obs_source_get_name(scene));
	if (name.isEmpty())
		return;
	const OBSSourceAutoRelease namedSource = obs_get_source_by_name(name.constData());
	if (namedSource.Get() == scene.Get())
		obs_frontend_open_projector("Scene", monitor, nullptr, name.constData());
}

QString monitorLabel(const QScreen &screen, int index)
{
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
	QString name = screen.name().simplified();
#else
	QString name = screen.model().simplified();
	if (name.size() > 1 && name.endsWith(QLatin1Char('-')))
		name.chop(1);
	name = name.simplified();
#endif
	if (name.isEmpty())
		name = QStringLiteral("%1 %2").arg(obsText("Display", "Display")).arg(index + 1);

	const QRect geometry = screen.geometry();
	const qreal pixelRatio = screen.devicePixelRatio();
	const int width = static_cast<int>(std::round(geometry.width() * pixelRatio / 2)) * 2;
	const int height = static_cast<int>(std::round(geometry.height() * pixelRatio / 2)) * 2;
	return QStringLiteral("%1: %2x%3 @ %4,%5").arg(name).arg(width).arg(height).arg(geometry.x()).arg(geometry.y());
}

void addProjectorMenu(QMenu &menu, const QString &uuid)
{
	auto *projectorMenu = menu.addMenu(obsText("Projector.Open.Scene", "Open Scene Projector"));
	const auto screens = QGuiApplication::screens();
	for (int i = 0; i < screens.size(); ++i) {
		const QPointer<QScreen> screen(screens[i]);
		projectorMenu->addAction(monitorLabel(*screen, i), projectorMenu, [uuid, screen] {
			const auto monitor = QGuiApplication::screens().indexOf(screen.data());
			if (monitor >= 0)
				openSceneProjector(uuid, static_cast<int>(monitor));
		});
	}
	if (!screens.isEmpty())
		projectorMenu->addSeparator();
	projectorMenu->addAction(obsText("Projector.Window", "New window"), projectorMenu,
				 [uuid] { openSceneProjector(uuid, -1); });
}

void addMultiviewAction(QMenu &menu, const QString &uuid, obs_source_t *scene, bool locked)
{
	const OBSDataAutoRelease settings = obs_source_get_private_settings(scene);
	if (!settings)
		return;

	obs_data_set_default_bool(settings, kShowInMultiview, true);
	auto *action = menu.addAction(obsText("ShowInMultiview", "Show in Multiview"));
	action->setCheckable(true);
	action->setChecked(obs_data_get_bool(settings, kShowInMultiview));
	action->setEnabled(sceneEditsAllowed(locked));

	const QPointer<ObsBridge> bridge = ObsBridge::get();
	const auto generation = bridge->collectionGeneration();
	QObject::connect(action, &QAction::triggered, &menu, [bridge, generation, uuid, locked](bool checked) {
		if (!bridge || bridge != ObsBridge::get() || bridge->collectionGeneration() != generation ||
		    !sceneEditsAllowed(locked))
			return;
		const auto source = resolveScene(uuid);
		if (!source)
			return;
		const OBSDataAutoRelease current = obs_source_get_private_settings(source);
		if (!current || obs_data_get_bool(current, kShowInMultiview) == checked)
			return;
		obs_data_set_bool(current, kShowInMultiview, checked);
		bridge->markDirty();
		bridge->refreshMultiview();
	});
}

void setSceneTransition(const QString &sceneUuid, const QString &transitionUuid)
{
	const auto scene = resolveScene(sceneUuid);
	if (!scene)
		return;
	const OBSDataAutoRelease settings = obs_source_get_private_settings(scene);
	if (!settings)
		return;

	if (transitionUuid.isEmpty()) {
		obs_data_set_string(settings, kTransition, "");
		ObsBridge::get()->markDirty();
		return;
	}

	// OBS keeps transitions in the frontend list and stores overrides by name.
	obs_frontend_source_list transitions = {};
	const auto releaseTransitions = qScopeGuard([&] { obs_frontend_source_list_free(&transitions); });
	obs_frontend_get_transitions(&transitions);
	for (size_t i = 0; i < transitions.sources.num; ++i) {
		auto *transition = transitions.sources.array[i];
		if (QString::fromUtf8(obs_source_get_uuid(transition)) != transitionUuid ||
		    obs_source_removed(transition))
			continue;

		obs_data_set_string(settings, kTransition, obs_source_get_name(transition));
		ObsBridge::get()->markDirty();
		return;
	}
}

void addTransitionMenu(QMenu &menu, const QString &uuid, obs_source_t *scene, bool locked)
{
	const OBSDataAutoRelease settings = obs_source_get_private_settings(scene);
	if (!settings)
		return;

	obs_data_set_default_int(settings, kDuration, kDefaultDuration);
	const QString currentTransition = QString::fromUtf8(obs_data_get_string(settings, kTransition));
	const auto currentDuration = std::clamp(obs_data_get_int(settings, kDuration),
						static_cast<long long>(kMinDuration),
						static_cast<long long>(kMaxDuration));
	auto *transitionMenu = menu.addMenu(obsText("TransitionOverride", "Transition Override"));
	auto *choices = new QActionGroup(transitionMenu);
	choices->setEnabled(!locked);

	auto addChoice = [&](const QString &label, const QString &transitionUuid, bool checked) {
		auto *action = transitionMenu->addAction(label);
		action->setData(transitionUuid);
		action->setCheckable(true);
		action->setChecked(checked);
		choices->addAction(action);
	};
	addChoice(obsText("None", "None"), {}, currentTransition.isEmpty());

	obs_frontend_source_list transitions = {};
	const auto releaseTransitions = qScopeGuard([&] { obs_frontend_source_list_free(&transitions); });
	obs_frontend_get_transitions(&transitions);
	for (size_t i = 0; i < transitions.sources.num; ++i) {
		auto *transition = transitions.sources.array[i];
		const QString transitionUuid = QString::fromUtf8(obs_source_get_uuid(transition));
		const QString name = QString::fromUtf8(obs_source_get_name(transition));
		if (!transitionUuid.isEmpty() && !name.isEmpty())
			addChoice(name, transitionUuid, name == currentTransition);
	}
	QObject::connect(choices, &QActionGroup::triggered, transitionMenu, [uuid, locked](QAction *action) {
		if (sceneEditsAllowed(locked))
			setSceneTransition(uuid, action->data().toString());
	});

	auto *duration = new QSpinBox(transitionMenu);
	duration->setAccessibleName(obsText("Basic.TransitionDuration", "Duration"));
	duration->setRange(kMinDuration, kMaxDuration);
	duration->setKeyboardTracking(false);
	duration->setSingleStep(50);
	duration->setSuffix(QStringLiteral(" ms"));
	duration->setValue(static_cast<int>(currentDuration));
	QObject::connect(duration, &QSpinBox::valueChanged, transitionMenu, [uuid, locked](int value) {
		if (!sceneEditsAllowed(locked))
			return;
		const auto scene = resolveScene(uuid);
		if (!scene)
			return;
		const OBSDataAutoRelease settings = obs_source_get_private_settings(scene);
		if (settings) {
			obs_data_set_int(settings, kDuration, value);
			ObsBridge::get()->markDirty();
		}
	});

	auto *durationAction = new QWidgetAction(transitionMenu);
	durationAction->setDefaultWidget(duration);
	durationAction->setEnabled(!locked);
	transitionMenu->addSeparator();
	transitionMenu->addAction(durationAction);
}
} // namespace

void SceneTools::addFilterClipboardActions(QMenu &menu, const QString &uuid, bool locked)
{
	const auto scene = resolveScene(uuid);
	if (!scene)
		return;

	const bool editsAllowed = sceneEditsAllowed(locked);
	auto *copy = menu.addAction(obsText("Copy.Filters", "Copy Filters"), &menu, [this, uuid] {
		const auto source = resolveScene(uuid);
		if (source && obs_source_filter_count(source) > 0)
			copiedFilters_ = obs_source_get_weak_source(source);
	});
	copy->setEnabled(obs_source_filter_count(scene) > 0);

	auto *paste = menu.addAction(obsText("Paste.Filters", "Paste Filters"), &menu, [this, uuid, locked] {
		if (!sceneEditsAllowed(locked))
			return;
		const auto destination = resolveScene(uuid);
		const auto source = OBSGetStrongRef(copiedFilters_);
		if (canPasteFilters(destination, source)) {
			const QByteArray before = filterSnapshot(uuid, destination);
			obs_source_copy_filters(destination, source);
			const QByteArray after = filterSnapshot(uuid, destination);
			if (!before.isEmpty() && !after.isEmpty() && before != after) {
				const auto title = obsText("Undo.Filters.Paste.Multiple", "Paste filters from %1 to %2")
							   .arg(QString::fromUtf8(obs_source_get_name(source)),
								QString::fromUtf8(obs_source_get_name(destination)))
							   .toUtf8();
				obs_frontend_add_undo_redo_action(title.constData(), restoreFilters, restoreFilters,
								  before.constData(), after.constData(), false);
			}
			ObsBridge::get()->markDirty();
		}
	});
	const auto copied = OBSGetStrongRef(copiedFilters_);
	paste->setEnabled(editsAllowed && canPasteFilters(scene, copied));
}

void SceneTools::addMenuActions(QMenu &menu, const QString &uuid, bool locked)
{
	const auto scene = resolveScene(uuid);
	if (!scene)
		return;
	addProjectorMenu(menu, uuid);
	menu.addSeparator();
	menu.addAction(obsText("Screenshot.Scene", "Save Scene Screenshot"), &menu, [uuid] {
		const auto source = resolveScene(uuid);
		if (source)
			obs_frontend_take_source_screenshot(source);
	});
	menu.addSeparator();
	auto *filters = menu.addAction(obsText("Filters", "Filters"), &menu, [uuid, locked] {
		if (!sceneEditsAllowed(locked))
			return;
		const auto source = resolveScene(uuid);
		if (source)
			obs_frontend_open_source_filters(source);
	});
	filters->setEnabled(sceneEditsAllowed(locked));

	menu.addSeparator();
	addTransitionMenu(menu, uuid, scene, !sceneEditsAllowed(locked));
	addMultiviewAction(menu, uuid, scene, locked);
}

void SceneTools::clearClipboard()
{
	copiedFilters_ = nullptr;
}
