/*
 * Rec lancé depuis OBS lui-même : avec l'option « Demander le nom de la vidéo », c'est Multi OBS qui le lance,
 * après sa fenêtre « Nom de la vidéo ».
 *
 * OBS ne permet pas d'annuler un départ de rec (son événement RECORDING_STARTING ne fait que prévenir). On se
 * met donc à sa place aux endroits où l'utilisateur le demande : bouton « Démarrer l'enregistrement », même
 * commande dans le menu de l'icône près de l'horloge, raccourci clavier d'OBS. Arrêter un rec, ou le lancer
 * quand Multi OBS n'est pas là, passe toujours par OBS comme d'habitude.
 *
 * Même principe pour le live : confirmation avant de le lancer, et bouton de streaming caché dans les OBS qui
 * ne servent pas au live.
 *
 * Licence : GPL-2.0-or-later, comme Multi OBS et OBS.
 */
#include <windows.h>
#include <delayimp.h>

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/config-file.h>
#include <util/platform.h>
#include <string.h>

#include "qt-abi.h"
#include "rec-guard.h"

#define GUARD_NS 5000000000LL

static volatile LONG64 guard_until;
static void (*ask_multiobs)(void);
static QObject *main_window;
/* OBSBasic::RecordActionTriggered et StreamActionTriggered : ce que font le bouton et le menu. */
static int record_slot = -1;
static int stream_slot = -1;

/* Live : tout se passe dans le fil de l'interface. */
static bool live_confirm, live_hidden, live_asking;
static LONG64 multiobs_until; /* Multi OBS ouvert (il se signale chaque seconde) : c'est lui qui pose la question */
static void (*ask_live)(void);
static QObject *stream_button, *stream_action;

class Clicks;
static Clicks *clicks;

static bool take_over(void)
{
	if ((LONG64)os_gettime_ns() >= InterlockedCompareExchange64(&guard_until, 0, 0) ||
	    obs_frontend_recording_active())
		return false;
	blog(LOG_INFO, "[multiobs-sync] rec demandé dans OBS : confié à Multi OBS (nom de la vidéo)");
	ask_multiobs();
	return true;
}

static void call_slot(QObject *object, int slot, void *arg)
{
	void *args[] = {nullptr, arg};
	if (object && slot >= 0)
		object->qt_metacall(QMetaObject::InvokeMetaMethod, slot, args);
}

/* Lance le live comme le bouton d'OBS, avec (warn) ou sans la confirmation d'OBS, quel que soit son réglage
 * « Afficher une boîte de dialogue au démarrage du stream » (remis ensuite). */
static void start_live(bool warn)
{
	typedef config_t *(*user_config_fn)(void);
	user_config_fn user_config = (user_config_fn)GetProcAddress(GetModuleHandleW(L"obs-frontend-api.dll"),
								    "obs_frontend_get_user_config");
	config_t *config = user_config ? user_config() : nullptr; /* OBS 31 et plus */
	bool before = config && config_get_bool(config, "BasicWindow", "WarnBeforeStartingStream");
	if (config)
		config_set_bool(config, "BasicWindow", "WarnBeforeStartingStream", warn);
	live_asking = warn;
	call_slot(main_window, stream_slot, nullptr);
	live_asking = false;
	if (config)
		config_set_bool(config, "BasicWindow", "WarnBeforeStartingStream", before);
}

/* true : live retenu (ignoré, ou en attente d'une réponse) ; false : OBS fait comme d'habitude. */
static bool hold_live(void)
{
	if (obs_frontend_streaming_active())
		return false; /* arrêt du live */
	if (live_hidden || live_asking) {
		blog(LOG_INFO, "[multiobs-sync] live demandé dans OBS : ignoré (%s)",
		     live_asking ? "confirmation déjà ouverte" : "cet OBS ne sert pas au live");
		return true;
	}
	if (!live_confirm)
		return false;
	if ((LONG64)os_gettime_ns() < multiobs_until) {
		blog(LOG_INFO, "[multiobs-sync] live demandé dans OBS : confirmation demandée par Multi OBS");
		ask_live();
		return true;
	}
	/* Multi OBS fermé : la confirmation d'OBS. Il ne la montre que si sa fenêtre est affichée. */
	HWND window = (HWND)obs_frontend_get_main_window_handle();
	if (!IsWindowVisible(window) || IsIconic(window))
		call_slot(main_window, main_window->metaObject()->indexOfSlot("showNormal()"), nullptr);
	SetForegroundWindow(window);
	start_live(true);
	return true;
}

static void confirmed(void *)
{
	if (clicks && !obs_frontend_streaming_active()) /* lancé d'ailleurs entre-temps : le bouton l'arrêterait */
		start_live(false);
}

extern "C" void live_guard_confirmed(void)
{
	obs_queue_task(OBS_TASK_UI, confirmed, NULL, false);
}

/* Reçoit les clics à la place d'OBS. Sans moc : deux méthodes (0 : rec, 1 : live), numérotées juste après
 * celles de QObject (la technique de QSignalSpy). */
class Clicks : public QObject {
public:
	Clicks() : QObject(nullptr) {}
	int qt_metacall(QMetaObject::Call call, int id, void **args) override
	{
		id = QObject::qt_metacall(call, id, args);
		if (id < 0 || call != QMetaObject::InvokeMetaMethod)
			return id;
		if (id == 0 && !take_over())
			call_slot(main_window, record_slot, nullptr);
		else if (id == 1 && !hold_live())
			call_slot(main_window, stream_slot, nullptr);
		return id - 2;
	}
};

template<typename Match> static QObject *find(QObject *parent, const Match &match)
{
	auto &children = parent->d_ptr->children;
	for (long long i = 0; i < children.size; i++) {
		QObject *child = children.ptr[i];
		if (!child)
			continue;
		if (match(child))
			return child;
		if (QObject *found = find(child, match))
			return found;
	}
	return nullptr;
}

static bool same(const QString &s, const wchar_t *text)
{
	return s.size == (long long)wcslen(text) && !wmemcmp(s.ptr, text, (size_t)s.size);
}

/* signal(bool) de sender : nous (méthode de Clicks) à la place de receiver (OBS). */
static bool replace(QObject *sender, const char *signal, QObject *receiver, int method)
{
	int index = sender->metaObject()->indexOfSignal(signal);
	char code[32] = "2"; /* ce qu'ajoute la macro SIGNAL() */
	strcat_s(code, signal);
	/* Rien à débrancher : ce bouton ne marche pas comme prévu, on le laisse à OBS. */
	if (index < 0 || !QObject::disconnect(sender, code, receiver, nullptr))
		return false;
	QMetaObject::connect(sender, index, clicks, clicks->metaObject()->methodCount() + method, 1 /* direct */,
			     nullptr);
	return true;
}

/* ------------------------------------------------------------------------- */
/* Raccourcis clavier d'OBS                                                   */

struct hotkey_press {
	obs_hotkey_id id;
	bool pressed;
	bool start_record;
	bool start_stream;
};

static bool check_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *key)
{
	hotkey_press *press = (hotkey_press *)data;
	if (id != press->id)
		return true;
	const char *name = obs_hotkey_get_name(key);
	press->start_record = name && !strcmp(name, "OBSBasic.StartRecording");
	press->start_stream = name && !strcmp(name, "OBSBasic.StartStreaming");
	return false;
}

static void run_hotkey(void *data)
{
	hotkey_press *press = (hotkey_press *)data;
	if (press->pressed)
		obs_enum_hotkeys(check_hotkey, press);
	if (!(press->start_record && take_over()) && !(press->start_stream && hold_live()))
		obs_hotkey_trigger_routed_callback(press->id, press->pressed);
	bfree(press);
}

/* Même chose que OBSBasic::HotkeyTriggered : le raccourci est traité dans le fil de l'interface. */
static void route_hotkey(void *, obs_hotkey_id id, bool pressed)
{
	hotkey_press *press = (hotkey_press *)bzalloc(sizeof(*press));
	press->id = id;
	press->pressed = pressed;
	obs_queue_task(OBS_TASK_UI, run_hotkey, press, false);
}

/* ------------------------------------------------------------------------- */

/* Qt est chargé à la demande (/DELAYLOAD) : avec un autre Qt, seule cette partie du module manque. */
static bool qt_available(void)
{
	if (!GetModuleHandleW(L"Qt6Core.dll") || !GetModuleHandleW(L"Qt6Gui.dll"))
		return false;
	__try {
		return SUCCEEDED(__HrLoadAllImportsForDll("Qt6Core.dll")) &&
		       SUCCEEDED(__HrLoadAllImportsForDll("Qt6Gui.dll"));
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}

static QObject *hook_button(const wchar_t *name, int method)
{
	QObject *controls = find(main_window, [](QObject *o) { return o->qt_metacast("OBSBasicControls") != nullptr; });
	QObject *button = controls ? find(controls, [&](QObject *o) {
		return o->qt_metacast("QPushButton") && same(o->objectName(), name);
	}) : nullptr;
	return button && replace(button, "clicked(bool)", controls, method) ? button : nullptr;
}

/* Commande du menu de l'icône près de l'horloge, reconnue à son texte (elle n'a pas de nom). */
static QObject *hook_tray(const char *text_id, int method)
{
	wchar_t label[256];
	const char *text = obs_frontend_get_locale_string(text_id);
	if (!text || !MultiByteToWideChar(CP_UTF8, 0, text, -1, label, 256))
		return nullptr;
	QObject *menu = find(main_window, [&](QObject *o) {
		return o->qt_metacast("QMenu") && find(o, [&](QObject *a) {
			return a->qt_metacast("QAction") && same(((QAction *)a)->text(), label);
		});
	});
	QObject *action = menu ? find(menu, [&](QObject *o) {
		return o->qt_metacast("QAction") && same(((QAction *)o)->text(), label);
	}) : nullptr;
	return action && replace(action, "triggered(bool)", main_window, method) ? action : nullptr;
}

static void set_visible(QObject *object, bool visible)
{
	if (object)
		call_slot(object, object->metaObject()->indexOfSlot("setVisible(bool)"), &visible);
}

extern "C" void live_guard_refresh(void)
{
	if (!clicks)
		return;
	bool visible = !live_hidden || obs_frontend_streaming_active();
	set_visible(stream_button, visible);
	set_visible(stream_action, visible);
}

struct live_settings {
	bool confirm, hidden;
};

static void apply_live(void *data)
{
	live_settings *s = (live_settings *)data;
	bool changed = s->hidden != live_hidden;
	live_confirm = s->confirm;
	live_hidden = s->hidden;
	multiobs_until = (LONG64)os_gettime_ns() + GUARD_NS;
	bfree(s);
	if (changed)
		live_guard_refresh();
}

extern "C" void live_guard_set(bool confirm, bool hidden)
{
	live_settings *s = (live_settings *)bzalloc(sizeof(*s));
	s->confirm = confirm;
	s->hidden = hidden;
	obs_queue_task(OBS_TASK_UI, apply_live, s, false);
}

extern "C" void rec_guard_install(void (*ask_record)(void), void (*ask_stream)(void))
{
	if (clicks)
		return;
	main_window = (QObject *)obs_frontend_get_main_window();
	if (main_window && qt_available()) {
		record_slot = main_window->metaObject()->indexOfSlot("RecordActionTriggered()");
		stream_slot = main_window->metaObject()->indexOfSlot("StreamActionTriggered()");
	}
	if (record_slot < 0 || stream_slot < 0) {
		blog(LOG_WARNING, "[multiobs-sync] boutons d'OBS non reconnus : laissés à OBS");
		return;
	}
	ask_multiobs = ask_record;
	ask_live = ask_stream;
	clicks = new Clicks();
	bool button = hook_button(L"recordButton", 0), tray = hook_tray("Basic.Main.StartRecording", 0);
	stream_button = hook_button(L"streamButton", 1);
	stream_action = hook_tray("Basic.Main.StartStreaming", 1);
	obs_hotkey_set_callback_routing_func(route_hotkey, NULL);
	blog(LOG_INFO, "[multiobs-sync] suivis dans OBS : rec (bouton %s, icône %s), live (bouton %s, icône %s)",
	     button ? "oui" : "non", tray ? "oui" : "non", stream_button ? "oui" : "non", stream_action ? "oui" : "non");
	live_guard_refresh();
}

extern "C" void rec_guard_remove(void)
{
	if (!clicks)
		return;
	obs_hotkey_set_callback_routing_func(NULL, NULL); /* OBS se ferme : plus aucun raccourci */
	delete clicks;
	clicks = nullptr;
	stream_button = stream_action = nullptr;
}

extern "C" void rec_guard_set(bool on)
{
	InterlockedExchange64(&guard_until, on ? (LONG64)os_gettime_ns() + GUARD_NS : 0);
}

extern "C" bool rec_guard_installed(void)
{
	return clicks != nullptr;
}
