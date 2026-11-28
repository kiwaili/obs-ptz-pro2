#include <obs-frontend-api.h>
#include <obs-module.h>

#include "camera.hpp"
#include "ptz-dock.hpp"

#include <QtCore/QPointer>

#include <vector>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("obs-ptz-pro2", "en-US")

const char *obs_module_name(void)
{
	return "PTZ Pro 2";
}

const char *obs_module_description(void)
{
	return "Pan, tilt, and zoom for a USB Logitech PTZ Pro 2";
}

namespace {

// OBS deletes the dock with the main window, before obs_module_unload.
// A raw pointer would dangle and shutdown() would abort on quit.
QPointer<PtzDock> dock;

enum class Action { Hold, Home, Recall, Save };

struct Binding {
	obs_hotkey_id id = OBS_INVALID_HOTKEY_ID;
	Action action = Action::Hold;
	PtzDock::Hold hold = PtzDock::Hold::Left;
	int preset = 0;
};

std::vector<Binding> bindings;

void hotkey_pressed(void *, obs_hotkey_id id, obs_hotkey_t *, bool pressed)
{
	if (!dock)
		return;
	for (const Binding &binding : bindings) {
		if (binding.id != id)
			continue;
		if (binding.action == Action::Hold) {
			dock->set_hold(binding.hold, pressed);
			return;
		}
		if (!pressed)
			return;
		if (binding.action == Action::Home)
			dock->home();
		else if (binding.action == Action::Recall)
			dock->recall_preset(binding.preset);
		else if (binding.action == Action::Save)
			dock->save_preset(binding.preset);
		return;
	}
}

void add_hold(const char *name, const char *description, PtzDock::Hold hold)
{
	Binding binding;
	binding.action = Action::Hold;
	binding.hold = hold;
	binding.id = obs_hotkey_register_frontend(name, obs_module_text(description), hotkey_pressed, nullptr);
	bindings.push_back(binding);
}

void add_action(const char *name, const char *description, Action action, int preset)
{
	Binding binding;
	binding.action = action;
	binding.preset = preset;
	binding.id = obs_hotkey_register_frontend(name, obs_module_text(description), hotkey_pressed, nullptr);
	bindings.push_back(binding);
}

void create_ui()
{
	if (dock)
		return;

	ptz::set_logger([](int level, const char *message) {
		int log_level = LOG_INFO;
		if (level == 1)
			log_level = LOG_WARNING;
		else if (level >= 2)
			log_level = LOG_ERROR;
		blog(log_level, "[ptz-pro2] %s", message);
	});

	QWidget *main_window = static_cast<QWidget *>(obs_frontend_get_main_window());
	dock = new PtzDock(main_window);
	obs_frontend_add_dock_by_id("obs-ptz-pro2-dock", obs_module_text("Dock.Title"), dock);

	add_hold("ptz_pro2.pan_left", "Hotkey.PanLeft", PtzDock::Hold::Left);
	add_hold("ptz_pro2.pan_right", "Hotkey.PanRight", PtzDock::Hold::Right);
	add_hold("ptz_pro2.tilt_up", "Hotkey.TiltUp", PtzDock::Hold::Up);
	add_hold("ptz_pro2.tilt_down", "Hotkey.TiltDown", PtzDock::Hold::Down);
	add_hold("ptz_pro2.zoom_in", "Hotkey.ZoomIn", PtzDock::Hold::ZoomIn);
	add_hold("ptz_pro2.zoom_out", "Hotkey.ZoomOut", PtzDock::Hold::ZoomOut);
	add_hold("ptz_pro2.focus_near", "Hotkey.FocusNear", PtzDock::Hold::FocusNear);
	add_hold("ptz_pro2.focus_far", "Hotkey.FocusFar", PtzDock::Hold::FocusFar);
	add_action("ptz_pro2.home", "Hotkey.Home", Action::Home, 0);
	add_action("ptz_pro2.preset_1", "Hotkey.Preset1", Action::Recall, 1);
	add_action("ptz_pro2.preset_2", "Hotkey.Preset2", Action::Recall, 2);
	add_action("ptz_pro2.preset_3", "Hotkey.Preset3", Action::Recall, 3);
	add_action("ptz_pro2.save_preset_1", "Hotkey.SavePreset1", Action::Save, 1);
	add_action("ptz_pro2.save_preset_2", "Hotkey.SavePreset2", Action::Save, 2);
	add_action("ptz_pro2.save_preset_3", "Hotkey.SavePreset3", Action::Save, 3);
}

void release_hotkeys()
{
	for (const Binding &binding : bindings)
		obs_hotkey_unregister(binding.id);
	bindings.clear();
}

void on_frontend_event(enum obs_frontend_event event, void *)
{
	if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING) {
		create_ui();
	} else if (event == OBS_FRONTEND_EVENT_EXIT && dock) {
		// Join the camera thread before Qt destroys the widget.
		release_hotkeys();
		dock->shutdown();
	}
}

} /* namespace */

bool obs_module_load(void)
{
	obs_frontend_add_event_callback(on_frontend_event, nullptr);
	return true;
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(on_frontend_event, nullptr);
	release_hotkeys();
	// Normal quit already destroyed the dock. remove_dock deletes it only
	// when the window is still up, such as a plugin unload while OBS runs.
	if (!dock)
		return;
	dock->shutdown();
	obs_frontend_remove_dock("obs-ptz-pro2-dock");
}
