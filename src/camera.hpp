#pragma once

#include <cstdint>
#include <string>
#include <vector>

/* Logitech PTZ Pro 2 (CC2900ep) control.
 *
 * The picture is ordinary UVC video, which OBS already captures. Pan, tilt,
 * zoom, focus, and the remote's presets are USB control requests on the
 * video-control interface. macOS does not expose those, so this talks to the
 * device directly. The video interface stays with whatever app is streaming.
 */

namespace ptz {

constexpr uint16_t kVendorLogitech = 0x046d;
constexpr uint16_t kProductPtzPro2 = 0x085f;

enum class PanTiltMode {
	None,
	/* UVC relative control: a direction keeps moving until a stop is sent. */
	Relative,
	/* Logitech extension unit: each request is one step. */
	Step,
};

struct CameraInfo {
	uint32_t location_id = 0;
	std::string name;
};

struct Caps {
	PanTiltMode pan_tilt = PanTiltMode::None;
	int pan_speed_min = 1;
	int pan_speed_max = 1;
	int tilt_speed_min = 1;
	int tilt_speed_max = 1;

	bool zoom_abs = false;
	bool zoom_rel = false;
	int zoom_min = 0;
	int zoom_max = 0;
	int zoom_step = 1;
	int zoom_cur = 0;
	int zoom_def = 0;

	bool focus_abs = false;
	bool focus_rel = false;
	bool focus_auto = false;
	bool focus_auto_on = true;
	int focus_min = 0;
	int focus_max = 0;
	int focus_step = 1;
	int focus_cur = 0;

	bool presets = false;
};

/* level: 0 info, 1 warning, 2 error. The default logger prints warnings and errors. */
using LogFn = void (*)(int level, const char *message);
void set_logger(LogFn fn);

class Camera {
public:
	Camera();
	~Camera();

	Camera(const Camera &) = delete;
	Camera &operator=(const Camera &) = delete;

	static std::vector<CameraInfo> list();

	/* location_id 0 opens the first PTZ Pro 2. */
	bool open(uint32_t location_id);
	void close();
	bool ok() const;

	const std::string &name() const;
	uint32_t location_id() const;
	const std::string &last_error() const;
	const Caps &caps() const;

	/* Re-reads zoom and autofocus. A failed read means the camera is gone. */
	bool refresh();

	/* Directions are -1, 0, or +1. Pan +1 is right, tilt +1 is up, unless the
	 * caller has already inverted them. speed is clamped to the camera's range. */
	bool move(int pan_dir, int tilt_dir, int speed);
	bool stop_move();

	/* Zoom +1 is telephoto, -1 is wide. */
	bool zoom(int dir, int speed);
	bool stop_zoom();
	bool set_zoom(int value);

	/* Focus +1 is toward infinity, -1 is near. */
	bool focus(int dir, int speed);
	bool stop_focus();
	bool set_focus(int value);
	bool set_autofocus(bool enabled);

	bool home();
	bool recall_preset(int index);
	bool save_preset(int index);

private:
	struct Impl;
	Impl *impl_;
};

} /* namespace ptz */
