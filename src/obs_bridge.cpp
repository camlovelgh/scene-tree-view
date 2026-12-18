// Copyright (C) 2026 rockbenben <rockbenben@users.noreply.github.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "obs_bridge.h"
#include "tree_dock.h"
#include <QAbstractItemView>
#include <QDockWidget>
#include <QScrollBar>
#include <QtMath>
#include <algorithm>
#include <vector>
#include <obs-module.h>
#include <obs.h>
#include <plugin-support.h>
#include <util/config-file.h>

static ObsBridge *g_bridge = nullptr;
ObsBridge *ObsBridge::get()
{
	return g_bridge;
}
void ObsBridge::create()
{
	if (!g_bridge)
		g_bridge = new ObsBridge();
}
void ObsBridge::destroy()
{
	delete g_bridge;
	g_bridge = nullptr;
}

namespace {
int countNodes(const QString &json)
{
	return json.count(QLatin1String("\"t\":"));
}
} // namespace

ObsBridge::ObsBridge()
{
	saveTimer_.setSingleShot(true);
	saveTimer_.setInterval(2000);
	connect(&saveTimer_, &QTimer::timeout, [] { obs_frontend_save(); });
	obs_frontend_add_event_callback(&ObsBridge::frontendEvent, this);
	obs_frontend_add_save_callback(&ObsBridge::frontendSaveLoad, this);
	signal_handler_connect(obs_get_signal_handler(), "source_rename", &ObsBridge::sourceRenamed, this);
	registerHotkeys();
}

ObsBridge::~ObsBridge()
{
	unwatchSceneSources();
	unregisterHotkeys();
	signal_handler_disconnect(obs_get_signal_handler(), "source_rename", &ObsBridge::sourceRenamed, this);
	obs_frontend_remove_save_callback(&ObsBridge::frontendSaveLoad, this);
	obs_frontend_remove_event_callback(&ObsBridge::frontendEvent, this);
}

void ObsBridge::markDirty()
{
	saveTimer_.start();
}

void ObsBridge::frontendSaveLoad(obs_data_t *save_data, bool saving, void *ptr)
{
	auto *b = static_cast<ObsBridge *>(ptr);
	if (saving) {
		std::map<QString, QString> uuidToName;
		for (const auto &cv : b->liveCanvases())
			for (const auto &sc : cv.scenes)
				uuidToName[sc.uuid] = sc.name;
		b->store.stampSceneNames(uuidToName);

		obs_data_set_string(save_data, "scene_anchor", b->store.toJson().toUtf8().constData());
		b->saveHotkeys();
	} else {
		const char *json = obs_data_get_string(save_data, "scene_anchor");
		if (json && *json)
			b->store.fromJson(QString::fromUtf8(json));
		else
			b->store.clear();
	}
}

static void pruneToLive(ObsBridge *b)
{
	b->store.resolveAndPrune(b->liveCanvases());
}

void ObsBridge::frontendEvent(enum obs_frontend_event event, void *ptr)
{
	auto *b = static_cast<ObsBridge *>(ptr);
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		b->loadHotkeys();
		[[fallthrough]];
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
		pruneToLive(b);
		emit b->needsRebuild();
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP:
		b->store.clear();
		emit b->needsRebuild();
		break;
	case OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED:
		emit b->needsRebuild();
		break;
	case OBS_FRONTEND_EVENT_SCENE_CHANGED: {
		emit b->sceneStateChanged();
		break;
	}
	case OBS_FRONTEND_EVENT_PREVIEW_SCENE_CHANGED:
	case OBS_FRONTEND_EVENT_STUDIO_MODE_ENABLED:
	case OBS_FRONTEND_EVENT_STUDIO_MODE_DISABLED:
		emit b->sceneStateChanged();
		break;
	case OBS_FRONTEND_EVENT_THEME_CHANGED:
		emit b->needsRebuild();
		break;
	default:
		break;
	}
}

void ObsBridge::sourceRenamed(void *ptr, calldata_t *cd)
{
	auto *b = static_cast<ObsBridge *>(ptr);
	obs_source_t *source = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	if (obs_scene_from_source(source)) {
		QMetaObject::invokeMethod(b, [b] { emit b->needsRebuild(); }, Qt::QueuedConnection);
	}
	QMetaObject::invokeMethod(
		b,
		[b] {
			if (!b->watchedSceneUuid_.isEmpty())
				emit b->sourcesChanged(b->watchedSceneUuid_);
		},
		Qt::QueuedConnection);
}

std::vector<LiveCanvas> ObsBridge::liveCanvases() const
{
	std::vector<LiveCanvas> out;
	obs_canvas_t *main = obs_get_main_canvas();
	if (!main)
		return out;
	const QString mainUuid = QString::fromUtf8(obs_canvas_get_uuid(main));
	LiveCanvas lc;
	lc.uuid = mainUuid;
	struct obs_frontend_source_list sl = {};
	obs_frontend_get_scenes(&sl);
	for (size_t j = 0; j < sl.sources.num; j++) {
		obs_source_t *s = sl.sources.array[j];
		obs_canvas_t *sc = obs_source_get_canvas(s);
		const bool isMain = !sc || QString::fromUtf8(obs_canvas_get_uuid(sc)) == mainUuid;
		obs_canvas_release(sc);
		if (isMain)
			lc.scenes.push_back(
				{QString::fromUtf8(obs_source_get_uuid(s)), QString::fromUtf8(obs_source_get_name(s))});
	}
	obs_frontend_source_list_free(&sl);
	out.push_back(std::move(lc));
	obs_canvas_release(main);
	return out;
}

QString ObsBridge::currentSceneUuid() const
{
	obs_source_t *s = obs_frontend_get_current_scene();
	if (!s)
		return {};
	const QString u = QString::fromUtf8(obs_source_get_uuid(s));
	obs_source_release(s);
	return u;
}

QString ObsBridge::currentPreviewUuid() const
{
	if (!obs_frontend_preview_program_mode_active())
		return {};
	obs_source_t *s = obs_frontend_get_current_preview_scene();
	if (!s)
		return {};
	const QString u = QString::fromUtf8(obs_source_get_uuid(s));
	obs_source_release(s);
	return u;
}

QString ObsBridge::activeTargetSceneUuid() const
{
	if (obs_frontend_preview_program_mode_active()) {
		const QString preview = currentPreviewUuid();
		if (!preview.isEmpty())
			return preview;
	}
	return currentSceneUuid();
}

QString ObsBridge::sceneNameByUuid(const QString &uuid) const
{
	if (uuid.isEmpty())
		return {};
	obs_source_t *s = obs_get_source_by_uuid(uuid.toUtf8().constData());
	if (!s)
		return {};
	const QString name = QString::fromUtf8(obs_source_get_name(s));
	obs_source_release(s);
	return name;
}

namespace {
SceneSourceItem buildSourceItem(obs_sceneitem_t *item)
{
	SceneSourceItem out;
	out.id = obs_sceneitem_get_id(item);
	out.visible = obs_sceneitem_visible(item);
	out.locked = obs_sceneitem_locked(item);
	out.selected = obs_sceneitem_selected(item);
	out.isGroup = obs_sceneitem_is_group(item);
	obs_source_t *src = obs_sceneitem_get_source(item);
	if (src) {
		out.name = QString::fromUtf8(obs_source_get_name(src));
		out.sourceUuid = QString::fromUtf8(obs_source_get_uuid(src));
		out.sourceId = QString::fromUtf8(obs_source_get_id(src));
	}
	if (out.isGroup) {
		obs_sceneitem_group_enum_items(
			item,
			[](obs_scene_t *, obs_sceneitem_t *child, void *param) -> bool {
				auto *vec = static_cast<std::vector<SceneSourceItem> *>(param);
				vec->push_back(buildSourceItem(child));
				return true;
			},
			&out.children);
		std::reverse(out.children.begin(), out.children.end());
	}
	return out;
}

struct FindItemCtx {
	int64_t targetId = 0;
	obs_sceneitem_t *found = nullptr;
};

obs_sceneitem_t *findSceneItemRecursive(obs_scene_t *scene, int64_t itemId)
{
	if (!scene)
		return nullptr;
	if (obs_sceneitem_t *direct = obs_scene_find_sceneitem_by_id(scene, itemId))
		return direct;
	FindItemCtx ctx{itemId, nullptr};
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) -> bool {
			auto *c = static_cast<FindItemCtx *>(param);
			if (!obs_sceneitem_is_group(item))
				return true;
			obs_sceneitem_group_enum_items(
				item,
				[](obs_scene_t *, obs_sceneitem_t *child, void *p2) -> bool {
					auto *c2 = static_cast<FindItemCtx *>(p2);
					if (obs_sceneitem_get_id(child) == c2->targetId) {
						c2->found = child;
						return false;
					}
					return true;
				},
				c);
			return c->found == nullptr;
		},
		&ctx);
	return ctx.found;
}

static const char *const kSceneSignals[] = {
	"item_add", "item_remove", "item_visible", "item_locked", "reorder", "item_select", "item_deselect",
};
} // namespace

std::vector<SceneSourceItem> ObsBridge::sceneSources(const QString &sceneUuid) const
{
	std::vector<SceneSourceItem> items;
	if (sceneUuid.isEmpty())
		return items;
	obs_source_t *s = obs_get_source_by_uuid(sceneUuid.toUtf8().constData());
	if (!s)
		return items;
	obs_scene_t *scene = obs_scene_from_source(s);
	if (scene) {
		obs_scene_enum_items(
			scene,
			[](obs_scene_t *, obs_sceneitem_t *item, void *param) -> bool {
				auto *vec = static_cast<std::vector<SceneSourceItem> *>(param);
				vec->push_back(buildSourceItem(item));
				return true;
			},
			&items);
		// obs_scene_enum_items yields bottom-to-top; reverse for top-to-bottom OBS UI order.
		std::reverse(items.begin(), items.end());
	}
	obs_source_release(s);
	return items;
}

void ObsBridge::setSceneItemVisible(const QString &sceneUuid, int64_t itemId, bool visible)
{
	if (sceneUuid.isEmpty())
		return;
	obs_source_t *s = obs_get_source_by_uuid(sceneUuid.toUtf8().constData());
	if (!s)
		return;
	if (obs_scene_t *scene = obs_scene_from_source(s)) {
		if (obs_sceneitem_t *item = findSceneItemRecursive(scene, itemId))
			obs_sceneitem_set_visible(item, visible);
	}
	obs_source_release(s);
}

void ObsBridge::setSceneItemLocked(const QString &sceneUuid, int64_t itemId, bool locked)
{
	if (sceneUuid.isEmpty())
		return;
	obs_source_t *s = obs_get_source_by_uuid(sceneUuid.toUtf8().constData());
	if (!s)
		return;
	if (obs_scene_t *scene = obs_scene_from_source(s)) {
		if (obs_sceneitem_t *item = findSceneItemRecursive(scene, itemId))
			obs_sceneitem_set_locked(item, locked);
	}
	obs_source_release(s);
}

void ObsBridge::selectSceneItem(const QString &sceneUuid, int64_t itemId, bool solo)
{
	if (sceneUuid.isEmpty())
		return;
	obs_source_t *s = obs_get_source_by_uuid(sceneUuid.toUtf8().constData());
	if (!s)
		return;
	if (obs_scene_t *scene = obs_scene_from_source(s)) {
		if (solo) {
			obs_scene_enum_items(
				scene,
				[](obs_scene_t *, obs_sceneitem_t *item, void *) -> bool {
					obs_sceneitem_select(item, false);
					if (obs_sceneitem_is_group(item)) {
						obs_sceneitem_group_enum_items(
							item,
							[](obs_scene_t *, obs_sceneitem_t *child, void *) -> bool {
								obs_sceneitem_select(child, false);
								return true;
							},
							nullptr);
					}
					return true;
				},
				nullptr);
		}
		if (obs_sceneitem_t *item = findSceneItemRecursive(scene, itemId))
			obs_sceneitem_select(item, true);
	}
	obs_source_release(s);
}

void ObsBridge::sceneSignalCb(void *ptr, calldata_t *)
{
	auto *b = static_cast<ObsBridge *>(ptr);
	QMetaObject::invokeMethod(
		b,
		[b] {
			if (!b->watchedSceneUuid_.isEmpty())
				emit b->sourcesChanged(b->watchedSceneUuid_);
		},
		Qt::QueuedConnection);
}

void ObsBridge::unwatchSceneSources()
{
	if (watchedSceneUuid_.isEmpty())
		return;
	obs_source_t *s = obs_get_source_by_uuid(watchedSceneUuid_.toUtf8().constData());
	if (s) {
		if (signal_handler_t *sh = obs_source_get_signal_handler(s)) {
			for (const char *sig : kSceneSignals)
				signal_handler_disconnect(sh, sig, &ObsBridge::sceneSignalCb, this);
		}
		obs_source_release(s);
	}
	watchedSceneUuid_.clear();
}

void ObsBridge::watchSceneSources(const QString &sceneUuid)
{
	if (watchedSceneUuid_ == sceneUuid)
		return;
	unwatchSceneSources();
	if (sceneUuid.isEmpty())
		return;
	obs_source_t *s = obs_get_source_by_uuid(sceneUuid.toUtf8().constData());
	if (!s)
		return;
	if (signal_handler_t *sh = obs_source_get_signal_handler(s)) {
		for (const char *sig : kSceneSignals)
			signal_handler_connect(sh, sig, &ObsBridge::sceneSignalCb, this);
		watchedSceneUuid_ = sceneUuid;
	}
	obs_source_release(s);
}

bool ObsBridge::isMainCanvasScene(const QString &uuid) const
{
	obs_source_t *s = obs_get_source_by_uuid(uuid.toUtf8().constData());
	if (!s)
		return false;
	obs_canvas_t *sc = obs_source_get_canvas(s);
	obs_source_release(s);
	if (!sc)
		return true;
	obs_canvas_t *main = obs_get_main_canvas();
	if (!main) {
		obs_canvas_release(sc);
		return false;
	}
	const bool isMain = QString::fromUtf8(obs_canvas_get_uuid(sc)) == QString::fromUtf8(obs_canvas_get_uuid(main));
	obs_canvas_release(sc);
	obs_canvas_release(main);
	return isMain;
}

void ObsBridge::switchToScene(const QString &uuid)
{
	if (!isMainCanvasScene(uuid)) {
		obs_log(LOG_WARNING, "switchToScene: refused non-main-canvas scene %s", uuid.toUtf8().constData());
		return;
	}
	obs_source_t *s = obs_get_source_by_uuid(uuid.toUtf8().constData());
	if (!s)
		return;
	if (obs_frontend_preview_program_mode_active())
		obs_frontend_set_current_preview_scene(s);
	else
		obs_frontend_set_current_scene(s);
	obs_source_release(s);
}

void ObsBridge::syncBuiltinDockScroll(const char *dockObjectName, const char *viewObjectName, int value,
				      int maximum) const
{
	if (!option("ScrollSync", true))
		return;
	auto *mainWin = static_cast<QWidget *>(obs_frontend_get_main_window());
	if (!mainWin)
		return;

	QAbstractItemView *targetView = nullptr;
	if (auto *dockWidget = mainWin->findChild<QDockWidget *>(QString::fromLatin1(dockObjectName)))
		targetView = dockWidget->findChild<QAbstractItemView *>(QString::fromLatin1(viewObjectName));
	if (!targetView)
		targetView = mainWin->findChild<QAbstractItemView *>(QString::fromLatin1(viewObjectName));
	if (!targetView)
		return;

	QScrollBar *targetBar = targetView->verticalScrollBar();
	if (!targetBar || targetBar->maximum() <= 0 || maximum <= 0)
		return;

	const double ratio = static_cast<double>(value) / static_cast<double>(maximum);
	const int targetVal = qBound(0, qRound(ratio * static_cast<double>(targetBar->maximum())), targetBar->maximum());
	if (targetBar->value() != targetVal)
		targetBar->setValue(targetVal);
}


static const char *kHotkeyFocusSearch = "SceneAnchor.FocusSearch";
static const char *kHotkeyCfgKey = "FocusSearchHotkey";

void ObsBridge::focusSearchHotkeyCb(void *data, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
	if (!pressed)
		return;
	auto *b = static_cast<ObsBridge *>(data);
	QMetaObject::invokeMethod(b, [b] { emit b->focusSearchRequested(); }, Qt::QueuedConnection);
}

void ObsBridge::registerHotkeys()
{
	if (focusSearchHotkey_ != OBS_INVALID_HOTKEY_ID)
		return;
	focusSearchHotkey_ = obs_hotkey_register_frontend(
		kHotkeyFocusSearch, obs_module_text("SceneAnchor.Hotkey.FocusSearch"), focusSearchHotkeyCb, this);
}

void ObsBridge::unregisterHotkeys()
{
	if (focusSearchHotkey_ == OBS_INVALID_HOTKEY_ID)
		return;
	obs_hotkey_unregister(focusSearchHotkey_);
	focusSearchHotkey_ = OBS_INVALID_HOTKEY_ID;
}

void ObsBridge::saveHotkeys() const
{
	if (focusSearchHotkey_ == OBS_INVALID_HOTKEY_ID)
		return;
	config_t *c = obs_frontend_get_user_config();
	if (!c)
		return;

	obs_data_array_t *arr = obs_hotkey_save(focusSearchHotkey_);
	if (!arr)
		return;

	obs_data_t *wrap = obs_data_create();
	obs_data_set_array(wrap, "bindings", arr);
	config_set_string(c, "SceneAnchor", kHotkeyCfgKey, obs_data_get_json(wrap));
	config_save(c);
	obs_data_release(wrap);
	obs_data_array_release(arr);
}

void ObsBridge::loadHotkeys()
{
	if (focusSearchHotkey_ == OBS_INVALID_HOTKEY_ID)
		return;
	config_t *c = obs_frontend_get_user_config();
	if (!c)
		return;
	const char *json = config_get_string(c, "SceneAnchor", kHotkeyCfgKey);
	if (!json || !*json)
		return;
	obs_data_t *wrap = obs_data_create_from_json(json);
	if (!wrap)
		return;
	obs_data_array_t *arr = obs_data_get_array(wrap, "bindings");
	if (arr) {
		obs_hotkey_load(focusSearchHotkey_, arr);
		obs_data_array_release(arr);
	}
	obs_data_release(wrap);
}


bool ObsBridge::option(const char *key, bool def) const
{
	config_t *c = obs_frontend_get_user_config();
	if (!c)
		return def;
	config_set_default_bool(c, "SceneAnchor", key, def);
	return config_get_bool(c, "SceneAnchor", key);
}

void ObsBridge::setOption(const char *key, bool v)
{
	config_t *c = obs_frontend_get_user_config();
	if (!c)
		return;
	config_set_bool(c, "SceneAnchor", key, v);
	config_save(c);
}

void ObsBridge::treeRestore(const char *data)
{
	auto *b = get();
	if (!b)
		return;
	const QString json = QString::fromUtf8(data);
	b->store.fromJson(json);
	obs_log(LOG_INFO, "treeRestore: tree now has %d node(s)", countNodes(json));
	b->markDirty();
	emit b->needsRebuild();
}

void ObsBridge::applyTreeOp(const char *undoName, const std::function<bool()> &op)
{
	if (option("LayoutLocked", false))
		return;
	const QString before = store.toJson();
	if (!op())
		return;
	const QString after = store.toJson();
	if (before == after)
		return;
	obs_frontend_add_undo_redo_action(undoName, &ObsBridge::treeRestore, &ObsBridge::treeRestore,
					  before.toUtf8().constData(), after.toUtf8().constData(), false);
	obs_log(LOG_INFO, "applyTreeOp[%s]: %d -> %d node(s)", undoName, countNodes(before), countNodes(after));
	markDirty();
	emit needsRebuild();
}

void ObsBridge::silentTreeOp(const std::function<void()> &op)
{
	op();
	markDirty();
}
