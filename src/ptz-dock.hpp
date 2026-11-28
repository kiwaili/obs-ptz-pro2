#pragma once

#include "camera.hpp"

#include <QtWidgets/QWidget>

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QSlider;
class QTimer;

class PtzDock : public QWidget {
public:
	enum class Hold { Left, Right, Up, Down, ZoomIn, ZoomOut, FocusNear, FocusFar };

	explicit PtzDock(QWidget *parent = nullptr);
	~PtzDock() override;

	void shutdown();

	void set_hold(Hold hold, bool down);
	void stop_all();
	void home();
	void recall_preset(int index);
	void save_preset(int index);

private:
	struct Snapshot {
		bool connected = false;
		std::string name;
		std::string error;
		uint32_t location = 0;
		bool cameras_valid = false;
		std::vector<ptz::CameraInfo> cameras;
		ptz::Caps caps;
	};

	struct Motion {
		int pan = 0;
		int tilt = 0;
		int zoom = 0;
		int focus = 0;
		int speed = 5;
		bool operator==(const Motion &other) const
		{
			return pan == other.pan && tilt == other.tilt && zoom == other.zoom && focus == other.focus &&
			       speed == other.speed;
		}
	};

	enum class CmdType { Stop, Home, Recall, Save, ZoomAbs, Autofocus, Reopen };
	struct Command {
		CmdType type = CmdType::Stop;
		int a = 0;
		bool flag = false;
	};

	void build_ui();
	void load_settings();
	void save_settings();
	void recompute_motion();
	void enqueue(Command command);
	void run();
	void apply(const Snapshot &snapshot);
	void set_status(const QString &text);

	QLabel *status_ = nullptr;
	QComboBox *cameras_ = nullptr;
	QWidget *controls_ = nullptr;
	QWidget *speed_row_ = nullptr;
	QSlider *speed_ = nullptr;
	QSlider *zoom_ = nullptr;
	QCheckBox *autofocus_ = nullptr;
	QPushButton *focus_near_ = nullptr;
	QPushButton *focus_far_ = nullptr;
	QCheckBox *invert_pan_ = nullptr;
	QCheckBox *invert_tilt_ = nullptr;
	QTimer *hold_timer_ = nullptr;
	QTimer *zoom_timer_ = nullptr;

	bool updating_ = false;
	int pending_preset_ = 0;
	bool preset_held_ = false;

	std::mutex mutex_;
	std::condition_variable cv_;
	bool running_ = false;
	bool motion_dirty_ = false;
	Motion motion_;
	std::vector<Command> queue_;
	bool hold_left_ = false;
	bool hold_right_ = false;
	bool hold_up_ = false;
	bool hold_down_ = false;
	bool hold_zoom_in_ = false;
	bool hold_zoom_out_ = false;
	bool hold_focus_near_ = false;
	bool hold_focus_far_ = false;
	int speed_value_ = 5;
	bool invert_pan_value_ = false;
	bool invert_tilt_value_ = false;
	uint32_t location_ = 0;
	std::thread thread_;
};
