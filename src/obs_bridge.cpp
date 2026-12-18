// Copyright (C) 2026 rockbenben <rockbenben@users.noreply.github.com>
// SPDX-License-Identifier: GPL-2.0-or-later

#include "obs_bridge.h"
#include "auto_backup.h"
#include <QAbstractItemView>
#include <QDockWidget>
#include <QListWidget>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QSet>
#include <QSignalBlocker>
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

QStringList nativeOrder(const std::vector<LiveCanvas> &live)
{
	QStringList order;
	for (const auto &canvas : live)
		for (const auto &scene : canvas.scenes)
			order.push_back(scene.uuid);
	return order;
}

QStringList projectedOrder(const TreeStore &store, const std::vector<LiveCanvas> &live)
{
	QStringList order;
	for (const auto &row : planProjection(store, live))
		if (row.kind == RowPlan::Scene)
			order.push_back(row.uuid);
	return order;
}

QListWidget *nativeScenesWidget()
{
	auto *main = static_cast<QWidget *>(obs_frontend_get_main_window());
	return main ? main->findChild<QListWidget *>(QStringLiteral("scenes")) : nullptr;
}
} // namespace

ObsBridge::ObsBridge()
{
	saveTimer_.setSingleShot(true);
	saveTimer_.setInterval(2000);
	connect(&saveTimer_, &QTimer::timeout, this, [this] {
		if (scenesReady_)
			obs_frontend_save();
	});
	obs_frontend_add_event_callback(&ObsBridge::frontendEvent, this);
	obs_frontend_add_save_callback(&ObsBridge::frontendSaveLoad, this);
	signal_handler_connect(obs_get_signal_handler(), "source_rename", &ObsBridge::sourceRenamed, this);
}

ObsBridge::~ObsBridge()
{
	unwatchSceneSources();
	signal_handler_disconnect(obs_get_signal_handler(), "source_rename", &ObsBridge::sourceRenamed, this);
	obs_frontend_remove_save_callback(&ObsBridge::frontendSaveLoad, this);
	obs_frontend_remove_event_callback(&ObsBridge::frontendEvent, this);
}

void ObsBridge::refreshMultiview()
{
	// OBS 32/33 connect this signal to the multiview refresh. No rows are moved.
	auto *list = nativeScenesWidget();
	if (list && list->metaObject()->indexOfSignal("scenesReordered()") >= 0)
		QMetaObject::invokeMethod(list, "scenesReordered", Qt::DirectConnection);
}

void ObsBridge::markDirty()
{
	if (scenesReady_ && !saveTimer_.isActive())
		saveTimer_.start();
}

static QString collectionLabel()
{
    char *value = obs_frontend_get_current_scene_collection();
    const auto name = QString::fromUtf8(value ? value : "");
    bfree(value);
    return name;
}
QString ObsBridge::backupFolder()
{
    char *value = obs_module_config_path("layout-backups");
    const auto base = QString::fromUtf8(value ? value : "");
    bfree(value);
    return sj_layout::folder(base, collectionLabel());
}

void ObsBridge::frontendSaveLoad(obs_data_t *save_data, bool saving, void *ptr)
{
	auto *b = static_cast<ObsBridge *>(ptr);
	if (saving) {
		b->saveTimer_.stop();
		std::map<QString, QString> uuidToName;
		const auto live = b->liveCanvases();
		for (const auto &cv : live)
			for (const auto &sc : cv.scenes)
				uuidToName[sc.uuid] = sc.name;
		b->store.stampSceneNames(uuidToName);

		const auto layout = b->store.toJson();
        if (!b->damagedLayout_.isEmpty()) {
            obs_data_set_string(save_data, "scene_anchor", b->damagedLayout_.toUtf8().constData());
            return;
        }
        obs_data_set_string(save_data, "scene_anchor", layout.toUtf8().constData());
        if (b->scenesReady_ && !b->store.isForeign() && b->damagedLayout_.isEmpty() &&
            !sj_layout::save(backupFolder(), collectionLabel(), layout, live))
            obs_log(LOG_WARNING, "Layout backup skipped or failed");
	} else {
		const char *json = obs_data_get_string(save_data, "scene_anchor");
        b->damagedLayout_.clear();
        b->store.clear();
        if (json && *json) {
            const auto raw = QString::fromUtf8(json);
            const auto obj = QJsonDocument::fromJson(raw.toUtf8()).object();
            if ((obj["version"].toInt() == kTreeStoreVersion && !TreeStore::validLayout(raw)) || !b->store.fromJson(raw) || (!b->store.isForeign() && !obj["canvases"].isObject()))
                b->damagedLayout_ = raw;
        }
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
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
		b->scenesReady_ = true;
        if (!b->damagedLayout_.isEmpty()) {
            if (sj_layout::recover(backupFolder(), collectionLabel(), b->liveCanvases(), b->store)) {
                b->damagedLayout_.clear();
                obs_log(LOG_WARNING, "Recovered damaged layout from validated collection backup");
                b->markDirty();
            } else {
                obs_log(LOG_WARNING, "No matching backup for damaged layout");
            }
        }
		pruneToLive(b);
		b->lastNativeOrder_.clear();
		b->watchNativeSceneOrder();
		b->syncNativeSceneOrder();
		emit b->needsRebuild();
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING:
	case OBS_FRONTEND_EVENT_EXIT:
		b->scenesReady_ = false;
		++b->collectionGeneration_;
		b->saveTimer_.stop();
		emit b->sceneCollectionInvalidated();
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP:
		b->scenesReady_ = false;
		++b->collectionGeneration_;
		b->saveTimer_.stop();
		emit b->sceneCollectionInvalidated();
		b->store.clear();
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_RENAMED:
		++b->collectionGeneration_;
		emit b->sceneCollectionInvalidated();
		emit b->needsRebuild();
		break;
	case OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED:
		b->syncNativeSceneOrder();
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

void ObsBridge::watchNativeSceneOrder()
{
	auto *list = nativeScenesWidget();
	if (!list || list->model() == nativeSceneModel_)
		return;
	if (nativeSceneModel_)
		disconnect(nativeSceneModel_, nullptr, this, nullptr);
	nativeSceneModel_ = list->model();
	const auto scheduleSync = [this] {
		if (writingNativeOrder_ || nativeOrderUpdateQueued_ || !scenesReady_)
			return;
		nativeOrderUpdateQueued_ = true;
		const auto generation = collectionGeneration_;
		QMetaObject::invokeMethod(
			this,
			[this, generation] {
				nativeOrderUpdateQueued_ = false;
				if (generation == collectionGeneration_)
					syncNativeSceneOrder();
			},
			Qt::QueuedConnection);
	};
	connect(nativeSceneModel_.data(), &QAbstractItemModel::rowsMoved, this, scheduleSync);
	connect(nativeSceneModel_.data(), &QAbstractItemModel::rowsInserted, this, scheduleSync);
	connect(nativeSceneModel_.data(), &QAbstractItemModel::rowsRemoved, this, scheduleSync);
}

void ObsBridge::syncNativeSceneOrder()
{
	if (!scenesReady_ || writingNativeOrder_)
		return;
	const auto live = liveCanvases();
	if (live.empty())
		return;
	const auto order = nativeOrder(live);
	if (order == lastNativeOrder_)
		return;
	const bool initial = lastNativeOrder_.isEmpty();
	const QSet<QString> now(order.begin(), order.end());
	const QSet<QString> before(lastNativeOrder_.begin(), lastNativeOrder_.end());
	QStringList priorSurvivors, currentSurvivors;
	for (const auto &uuid : lastNativeOrder_)
		if (now.contains(uuid))
			priorSurvivors.push_back(uuid);
	for (const auto &uuid : order)
		if (before.contains(uuid))
			currentSurvivors.push_back(uuid);
	lastNativeOrder_ = order;
	if ((initial || priorSurvivors != currentSurvivors) && store.syncSiblingSceneOrder(live.front())) {
		markDirty();
		emit needsRebuild();
	}
}

bool ObsBridge::applyNativeSceneOrder(const std::vector<LiveCanvas> &live, const QStringList &order)
{
	const auto before = nativeOrder(live);
	if (live.size() != 1 || before.size() != order.size())
		return false;
	if (before == order)
		return true;
	auto *list = nativeScenesWidget();
	if (!list || list->model() != nativeSceneModel_ || list->count() != order.size() || list->isSortingEnabled())
		return false;
	std::map<QString, QListWidgetItem *> items;
	for (int row = 0; row < list->count(); ++row) {
		const auto &scene = live.front().scenes[row];
		auto *item = list->item(row);
		if (!item || item->text() != scene.name || !items.emplace(scene.uuid, item).second)
			return false;
	}
	const QSet<QString> unique(order.begin(), order.end());
	if (unique.size() != order.size())
		return false;
	for (const auto &uuid : order)
		if (!items.count(uuid))
			return false;

	const QScopedValueRollback<bool> writing(writingNativeOrder_, true);
	QSignalBlocker listSignalBlocker(list);
	// Qt moves the existing scene items, retaining the current item and OBS references.
	auto reorder = [&](const QStringList &requested) {
		for (int row = 0; row < list->count(); ++row) {
			const int from = list->row(items.at(requested[row]));
			if (from != row && !list->model()->moveRows({}, from, 1, {}, row))
				return false;
		}
		return true;
	};
	if (!reorder(order)) {
		if (!reorder(before))
			obs_log(LOG_WARNING, "Unable to restore OBS scene list order after a failed move");
		lastNativeOrder_ = nativeOrder(liveCanvases());
		return false;
	}
	lastNativeOrder_ = order;
	listSignalBlocker.unblock();
	QMetaObject::invokeMethod(list, "scenesReordered", Qt::DirectConnection);
	return true;
}

void ObsBridge::sourceRenamed(void *ptr, calldata_t *cd)
{
	auto *b = static_cast<ObsBridge *>(ptr);
	obs_source_t *source = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	if (obs_scene_from_source(source)) {
		const QString uuid = QString::fromUtf8(obs_source_get_uuid(source));
		if (!uuid.isEmpty())
			emit b->sceneLabelChanged(uuid);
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
	if (!scenesReady_)
		return;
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
	if (!b || !b->sceneOperationsReady())
		return;
	const QString json = QString::fromUtf8(data);
	TreeStore restored;
	if (!restored.fromJson(json))
		return;
	const auto live = b->liveCanvases();
	const auto order = projectedOrder(restored, live);
	if (order != projectedOrder(b->store, live) && !b->applyNativeSceneOrder(live, order))
		return;
	b->store = std::move(restored);
	obs_log(LOG_INFO, "treeRestore: tree now has %d node(s)", countNodes(json));
	b->markDirty();
	emit b->needsRebuild();
}

bool ObsBridge::applyTreeOp(const char *undoName, const std::function<bool()> &op)
{
	if (!scenesReady_ || option("LayoutLocked", false))
		return false;
	const QString before = store.toJson();
	if (!op())
		return false;
	const QString after = store.toJson();
	if (before == after)
		return false;
	const auto live = liveCanvases();
	TreeStore previous;
	previous.fromJson(before);
	const auto order = projectedOrder(store, live);
	if (order != projectedOrder(previous, live) && !applyNativeSceneOrder(live, order)) {
		store = std::move(previous);
		emit needsRebuild();
		return false;
	}
	damagedLayout_.clear();
	obs_frontend_add_undo_redo_action(undoName, &ObsBridge::treeRestore, &ObsBridge::treeRestore,
					  before.toUtf8().constData(), after.toUtf8().constData(), false);
	obs_log(LOG_INFO, "applyTreeOp[%s]: %d -> %d node(s)", undoName, countNodes(before), countNodes(after));
	markDirty();
	emit needsRebuild();
	return true;
}

void ObsBridge::silentTreeOp(const std::function<void()> &op)
{
	if (!scenesReady_)
		return;
	op();
	markDirty();
}
