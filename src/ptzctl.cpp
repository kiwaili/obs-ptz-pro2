#include "camera.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

namespace {

void usage()
{
	fprintf(stderr,
		"Usage:\n"
		"  ptzctl list\n"
		"  ptzctl status\n"
		"  ptzctl move <left|right|up|down|stop> [left|right|up|down] [--speed N] [--ms N]\n"
		"  ptzctl zoom <in|out|NUMBER>\n"
		"  ptzctl focus <near|far|auto|manual>\n"
		"  ptzctl home\n"
		"  ptzctl preset <1-8>\n"
		"  ptzctl save <1-8>\n");
}

const char *mode_name(ptz::PanTiltMode mode)
{
	switch (mode) {
	case ptz::PanTiltMode::Relative:
		return "relative";
	case ptz::PanTiltMode::Step:
		return "logitech-step";
	case ptz::PanTiltMode::None:
		return "none";
	}
	return "none";
}

bool open_first(ptz::Camera &camera)
{
	if (camera.open(0))
		return true;
	fprintf(stderr, "%s\n", camera.last_error().c_str());
	return false;
}

int command_status(ptz::Camera &camera)
{
	const ptz::Caps &caps = camera.caps();
	printf("%s\n", camera.name().c_str());
	printf("location: 0x%08x\n", camera.location_id());
	printf("pan/tilt: %s", mode_name(caps.pan_tilt));
	if (caps.pan_tilt == ptz::PanTiltMode::Relative)
		printf(" (pan speed %d-%d, tilt speed %d-%d)", caps.pan_speed_min, caps.pan_speed_max,
		       caps.tilt_speed_min, caps.tilt_speed_max);
	printf("\n");
	if (caps.zoom_abs)
		printf("zoom: %d (%d-%d, step %d, default %d)\n", caps.zoom_cur, caps.zoom_min, caps.zoom_max,
		       caps.zoom_step, caps.zoom_def);
	else
		printf("zoom: absolute control not available\n");
	printf("zoom relative: %s\n", caps.zoom_rel ? "yes" : "no");
	if (caps.focus_auto)
		printf("autofocus: %s\n", caps.focus_auto_on ? "on" : "off");
	printf("focus relative: %s\n", caps.focus_rel ? "yes" : "no");
	if (caps.focus_abs)
		printf("focus: %d (%d-%d)\n", caps.focus_cur, caps.focus_min, caps.focus_max);
	printf("presets: %s\n", caps.presets ? "yes" : "no");
	return 0;
}

int command_move(ptz::Camera &camera, int argc, char **argv)
{
	int pan = 0;
	int tilt = 0;
	int speed = 5;
	int ms = 400;
	for (int i = 0; i < argc; i++) {
		std::string arg = argv[i];
		if (arg == "--speed" && i + 1 < argc) {
			speed = atoi(argv[++i]);
		} else if (arg == "--ms" && i + 1 < argc) {
			ms = atoi(argv[++i]);
		} else if (arg == "left") {
			pan = -1;
		} else if (arg == "right") {
			pan = 1;
		} else if (arg == "up") {
			tilt = 1;
		} else if (arg == "down") {
			tilt = -1;
		} else if (arg == "stop") {
			pan = 0;
			tilt = 0;
		} else {
			fprintf(stderr, "Unknown move argument: %s\n", argv[i]);
			return 2;
		}
	}
	if (!camera.move(pan, tilt, speed)) {
		fprintf(stderr, "%s\n", camera.last_error().c_str());
		return 1;
	}
	if ((pan || tilt) && ms > 0 && camera.caps().pan_tilt == ptz::PanTiltMode::Step) {
		auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
		while (std::chrono::steady_clock::now() < deadline) {
			std::this_thread::sleep_for(std::chrono::milliseconds(120));
			if (!camera.move(pan, tilt, speed))
				break;
		}
	} else if ((pan || tilt) && ms > 0) {
		std::this_thread::sleep_for(std::chrono::milliseconds(ms));
	}
	if (pan || tilt)
		camera.stop_move();
	return 0;
}

} /* namespace */

int main(int argc, char **argv)
{
	if (argc < 2) {
		usage();
		return 2;
	}
	std::string cmd = argv[1];
	if (cmd == "list") {
		auto cameras = ptz::Camera::list();
		if (cameras.empty()) {
			fprintf(stderr, "No Logitech PTZ Pro 2 (046d:085f) found.\n");
			return 1;
		}
		for (const auto &camera : cameras)
			printf("0x%08x  %s\n", camera.location_id, camera.name.c_str());
		return 0;
	}
	if (cmd == "-h" || cmd == "--help" || cmd == "help") {
		usage();
		return 0;
	}

	ptz::Camera camera;
	if (!open_first(camera))
		return 1;

	int result = 0;
	if (cmd == "status") {
		result = command_status(camera);
	} else if (cmd == "move") {
		result = command_move(camera, argc - 2, argv + 2);
	} else if (cmd == "zoom" && argc >= 3) {
		std::string arg = argv[2];
		if (arg == "in")
			result = camera.zoom(1, 5) ? 0 : 1;
		else if (arg == "out")
			result = camera.zoom(-1, 5) ? 0 : 1;
		else
			result = camera.set_zoom(atoi(argv[2])) ? 0 : 1;
		if ((arg == "in" || arg == "out") && result == 0) {
			std::this_thread::sleep_for(std::chrono::milliseconds(300));
			camera.stop_zoom();
		}
		if (result != 0)
			fprintf(stderr, "%s\n", camera.last_error().c_str());
	} else if (cmd == "focus" && argc >= 3) {
		std::string arg = argv[2];
		if (arg == "auto")
			result = camera.set_autofocus(true) ? 0 : 1;
		else if (arg == "manual")
			result = camera.set_autofocus(false) ? 0 : 1;
		else if (arg == "near" || arg == "far") {
			result = camera.focus(arg == "far" ? 1 : -1, 5) ? 0 : 1;
			if (result == 0) {
				std::this_thread::sleep_for(std::chrono::milliseconds(300));
				camera.stop_focus();
			}
		} else {
			usage();
			result = 2;
		}
		if (result == 1)
			fprintf(stderr, "%s\n", camera.last_error().c_str());
	} else if (cmd == "home") {
		result = camera.home() ? 0 : 1;
		if (result != 0)
			fprintf(stderr, "%s\n", camera.last_error().c_str());
	} else if ((cmd == "preset" || cmd == "save") && argc >= 3) {
		int index = atoi(argv[2]);
		bool ok = cmd == "save" ? camera.save_preset(index) : camera.recall_preset(index);
		if (!ok) {
			fprintf(stderr, "%s\n", camera.last_error().empty() ? "Preset command failed" :
									       camera.last_error().c_str());
			result = 1;
		}
	} else {
		usage();
		result = 2;
	}
	camera.close();
	return result;
}
