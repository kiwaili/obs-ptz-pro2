#include "ptz-dock.hpp"

#include <obs-module.h>
#include <util/platform.h>

#include <QtCore/QMetaObject>
#include <QtCore/QSignalBlocker>
#include <QtCore/QTimer>
#include <QtGui/QFont>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSizePolicy>
#include <QtWidgets/QSlider>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <chrono>
#include <exception>
#include <utility>

namespace {

QString tr_key(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

QLabel *section_label(const char *key)
{
	auto *label = new QLabel(tr_key(key));
	QFont font = label->font();
	font.setBold(true);
	label->setFont(font);
	label->setContentsMargins(0, 8, 0, 0);
	return label;
}

QPushButton *pad_button(const QString &text)
{
	auto *button = new QPushButton(text);
	button->setFocusPolicy(Qt::NoFocus);
	button->setMinimumSize(64, 34);
	button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	button->setAutoRepeat(false);
	return button;
}

void add_pair(QVBoxLayout *layout, QPushButton *left, QPushButton *right)
{
	auto *row = new QHBoxLayout;
	row->setSpacing(8);
	row->addWidget(left, 1);
	row->addWidget(right, 1);
	layout->addLayout(row);
}

int axis_step(int minimum, int maximum, int resolution)
{
	int span = maximum - minimum;
	int step = std::max(resolution, span / 40);
	return step < 1 ? 1 : step;
}

bool persist_settings = true;

} /* namespace */

void PtzDock::set_persist_settings(bool enabled)
{
	persist_settings = enabled;
}

PtzDock::PtzDock(QWidget *parent) : QWidget(parent)
{
	build_ui();
	load_settings();
	running_ = true;
	thread_ = std::thread([this] { run(); });
}

PtzDock::~PtzDock()
{
	shutdown();
	if (persist_settings)
		save_settings();
}

void PtzDock::shutdown()
{
	try {
		{
			std::lock_guard<std::mutex> lock(mutex_);
			if (!running_ && !thread_.joinable())
				return;
			running_ = false;
		}
		cv_.notify_all();
		if (thread_.joinable())
			thread_.join();
	} catch (...) {
		try {
			if (thread_.joinable())
				thread_.detach();
		} catch (...) {
		}
	}
}

void PtzDock::build_ui()
{
	setObjectName("obs-ptz-pro2-dock");
	setMinimumWidth(260);
	auto *root = new QVBoxLayout(this);
	root->setContentsMargins(10, 10, 10, 10);
	root->setSpacing(8);

	status_ = new QLabel(tr_key("Status.Looking"));
	status_->setWordWrap(true);
	root->addWidget(status_);

	cameras_ = new QComboBox;
	cameras_->hide();
	root->addWidget(cameras_);
	connect(cameras_, &QComboBox::currentIndexChanged, this, [this](int index) {
		if (updating_ || index < 0)
			return;
		uint32_t location = cameras_->currentData().toUInt();
		{
			std::lock_guard<std::mutex> lock(mutex_);
			location_ = location;
		}
		enqueue({CmdType::Reopen, 0, false});
	});

	controls_ = new QWidget;
	auto *controls = new QVBoxLayout(controls_);
	controls->setContentsMargins(0, 0, 0, 0);
	controls->setSpacing(6);

	speed_row_ = new QWidget;
	auto *speed_layout = new QHBoxLayout(speed_row_);
	speed_layout->setContentsMargins(0, 0, 0, 0);
	speed_layout->setSpacing(8);
	auto *speed_label = new QLabel(tr_key("Speed"));
	speed_label->setToolTip(tr_key("Speed.Tip"));
	speed_layout->addWidget(speed_label);
	speed_ = new QSlider(Qt::Horizontal);
	speed_->setRange(1, 10);
	speed_->setValue(5);
	speed_->setFocusPolicy(Qt::NoFocus);
	speed_->setToolTip(tr_key("Speed.Tip"));
	speed_layout->addWidget(speed_, 1);
	controls->addWidget(speed_row_);
	connect(speed_, &QSlider::valueChanged, this, [this](int value) {
		if (updating_)
			return;
		std::lock_guard<std::mutex> lock(mutex_);
		speed_value_ = value;
		recompute_motion();
	});
	connect(speed_, &QSlider::sliderReleased, this, [this] { save_settings(); });

	controls->addWidget(section_label("Section.Move"));
	invert_pan_ = new QCheckBox(tr_key("InvertPan"));
	invert_tilt_ = new QCheckBox(tr_key("InvertTilt"));
	controls->addWidget(invert_pan_);
	controls->addWidget(invert_tilt_);
	auto invert_changed = [this](bool) {
		if (updating_)
			return;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			invert_pan_value_ = invert_pan_->isChecked();
			invert_tilt_value_ = invert_tilt_->isChecked();
			recompute_motion();
		}
		cv_.notify_all();
		save_settings();
	};
	connect(invert_pan_, &QCheckBox::toggled, this, invert_changed);
	connect(invert_tilt_, &QCheckBox::toggled, this, invert_changed);

	auto *up = pad_button(tr_key("Up"));
	auto *down = pad_button(tr_key("Down"));
	auto *left = pad_button(tr_key("Left"));
	auto *right = pad_button(tr_key("Right"));
	auto *stop = pad_button(tr_key("Stop"));
	auto *pad = new QGridLayout;
	pad->setHorizontalSpacing(8);
	pad->setVerticalSpacing(6);
	pad->setColumnStretch(0, 1);
	pad->setColumnStretch(1, 1);
	pad->setColumnStretch(2, 1);
	pad->addWidget(up, 0, 1);
	pad->addWidget(left, 1, 0);
	pad->addWidget(stop, 1, 1);
	pad->addWidget(right, 1, 2);
	pad->addWidget(down, 2, 1);
	controls->addLayout(pad);

	auto bind_hold = [this](QPushButton *button, Hold hold) {
		connect(button, &QPushButton::pressed, this, [this, hold] { set_hold(hold, true); });
		connect(button, &QPushButton::released, this, [this, hold] { set_hold(hold, false); });
	};
	bind_hold(up, Hold::Up);
	bind_hold(down, Hold::Down);
	bind_hold(left, Hold::Left);
	bind_hold(right, Hold::Right);
	connect(stop, &QPushButton::clicked, this, [this] { stop_all(); });

	controls->addWidget(section_label("Zoom"));
	zoom_ = new QSlider(Qt::Horizontal);
	zoom_->setRange(0, 1);
	zoom_->setFocusPolicy(Qt::NoFocus);
	controls->addWidget(zoom_);
	auto *wide = pad_button(tr_key("ZoomOut"));
	auto *tele = pad_button(tr_key("ZoomIn"));
	wide->setToolTip(tr_key("ZoomOut.Tip"));
	tele->setToolTip(tr_key("ZoomIn.Tip"));
	add_pair(controls, wide, tele);
	bind_hold(wide, Hold::ZoomOut);
	bind_hold(tele, Hold::ZoomIn);

	zoom_timer_ = new QTimer(this);
	zoom_timer_->setSingleShot(true);
	zoom_timer_->setInterval(40);
	connect(zoom_, &QSlider::valueChanged, this, [this](int) {
		if (!updating_)
			zoom_timer_->start();
	});
	connect(zoom_timer_, &QTimer::timeout, this, [this] {
		enqueue({CmdType::ZoomAbs, zoom_->value(), false});
	});

	controls->addWidget(section_label("Section.Focus"));
	autofocus_ = new QCheckBox(tr_key("Autofocus"));
	controls->addWidget(autofocus_);
	focus_near_ = pad_button(tr_key("FocusNear"));
	focus_far_ = pad_button(tr_key("FocusFar"));
	focus_near_->setToolTip(tr_key("FocusNear.Tip"));
	focus_far_->setToolTip(tr_key("FocusFar.Tip"));
	add_pair(controls, focus_near_, focus_far_);
	bind_hold(focus_near_, Hold::FocusNear);
	bind_hold(focus_far_, Hold::FocusFar);
	connect(autofocus_, &QCheckBox::toggled, this, [this](bool enabled) {
		if (updating_)
			return;
		focus_near_->setEnabled(!enabled);
		focus_far_->setEnabled(!enabled);
		enqueue({CmdType::Autofocus, 0, enabled});
	});

	controls->addWidget(section_label("Section.Place"));
	auto *home = new QPushButton(tr_key("Home"));
	home->setFocusPolicy(Qt::NoFocus);
	home->setMinimumHeight(34);
	home->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	controls->addWidget(home);
	connect(home, &QPushButton::clicked, this, [this] { this->home(); });

	auto *presets = new QGridLayout;
	presets->setHorizontalSpacing(8);
	presets->setVerticalSpacing(6);
	for (int column = 0; column < 3; column++)
		presets->setColumnStretch(column, 1);
	for (int index = 1; index <= 3; index++) {
		auto *recall = pad_button(QString::number(index));
		recall->setToolTip(tr_key("PresetRecall.Tip").arg(index));
		presets->addWidget(recall, 0, index - 1);
		connect(recall, &QPushButton::clicked, this, [this, index] {
			recall_preset(index);
			set_status(tr_key("RecalledPreset").arg(index));
		});

		auto *save = pad_button(tr_key("PresetSave"));
		save->setToolTip(tr_key("PresetSave.Tip").arg(index));
		presets->addWidget(save, 1, index - 1);
		connect(save, &QPushButton::clicked, this, [this, index] {
			save_preset(index);
			set_status(tr_key("SavedPreset").arg(index));
		});
	}
	controls->addLayout(presets);

	auto *hint = new QLabel(tr_key("PresetHint"));
	hint->setWordWrap(true);
	controls->addWidget(hint);

	controls_->setEnabled(false);
	root->addWidget(controls_);
	root->addStretch(1);
}

void PtzDock::load_settings()
{
	char *path = obs_module_config_path("ptz-pro2.json");
	if (!path)
		return;
	obs_data_t *data = obs_data_create_from_json_file(path);
	bfree(path);
	if (!data)
		return;
	int speed = (int)obs_data_get_int(data, "speed");
	bool invert_pan = obs_data_get_bool(data, "invert_pan");
	bool invert_tilt = obs_data_get_bool(data, "invert_tilt");
	obs_data_release(data);

	updating_ = true;
	if (speed >= 1) {
		speed_->setValue(std::clamp(speed, speed_->minimum(), speed_->maximum()));
		speed_value_ = speed_->value();
	}
	invert_pan_->setChecked(invert_pan);
	invert_tilt_->setChecked(invert_tilt);
	invert_pan_value_ = invert_pan;
	invert_tilt_value_ = invert_tilt;
	updating_ = false;
}

void PtzDock::save_settings()
{
	char *path = obs_module_config_path("ptz-pro2.json");
	if (!path)
		return;
	std::string file(path);
	bfree(path);
	auto slash = file.find_last_of('/');
	if (slash != std::string::npos)
		os_mkdirs(file.substr(0, slash).c_str());

	obs_data_t *data = obs_data_create();
	obs_data_set_int(data, "speed", speed_->value());
	obs_data_set_bool(data, "invert_pan", invert_pan_->isChecked());
	obs_data_set_bool(data, "invert_tilt", invert_tilt_->isChecked());
	obs_data_save_json(data, file.c_str());
	obs_data_release(data);
}

void PtzDock::recompute_motion()
{
	int pan = (hold_right_ ? 1 : 0) - (hold_left_ ? 1 : 0);
	int tilt = (hold_up_ ? 1 : 0) - (hold_down_ ? 1 : 0);
	if (invert_pan_value_)
		pan = -pan;
	if (invert_tilt_value_)
		tilt = -tilt;
	Motion next;
	next.pan = pan;
	next.tilt = tilt;
	next.zoom = (hold_zoom_in_ ? 1 : 0) - (hold_zoom_out_ ? 1 : 0);
	next.focus = (hold_focus_far_ ? 1 : 0) - (hold_focus_near_ ? 1 : 0);
	next.speed = speed_value_;
	if (!(next == motion_)) {
		motion_ = next;
		motion_dirty_ = true;
	}
}

void PtzDock::enqueue(Command command)
{
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (command.type == CmdType::ZoomAbs) {
			queue_.erase(std::remove_if(queue_.begin(), queue_.end(),
						    [](const Command &item) { return item.type == CmdType::ZoomAbs; }),
				     queue_.end());
		}
		queue_.push_back(command);
		if (queue_.size() > 32)
			queue_.erase(queue_.begin());
	}
	cv_.notify_all();
}

void PtzDock::set_hold(Hold hold, bool down)
{
	{
		std::lock_guard<std::mutex> lock(mutex_);
		switch (hold) {
		case Hold::Left:
			hold_left_ = down;
			break;
		case Hold::Right:
			hold_right_ = down;
			break;
		case Hold::Up:
			hold_up_ = down;
			break;
		case Hold::Down:
			hold_down_ = down;
			break;
		case Hold::ZoomIn:
			hold_zoom_in_ = down;
			break;
		case Hold::ZoomOut:
			hold_zoom_out_ = down;
			break;
		case Hold::FocusNear:
			hold_focus_near_ = down;
			break;
		case Hold::FocusFar:
			hold_focus_far_ = down;
			break;
		}
		recompute_motion();
	}
	cv_.notify_all();
}

void PtzDock::stop_all()
{
	{
		std::lock_guard<std::mutex> lock(mutex_);
		hold_left_ = hold_right_ = hold_up_ = hold_down_ = false;
		hold_zoom_in_ = hold_zoom_out_ = false;
		hold_focus_near_ = hold_focus_far_ = false;
		recompute_motion();
		queue_.push_back({CmdType::Stop, 0, false});
	}
	cv_.notify_all();
}

void PtzDock::home()
{
	enqueue({CmdType::Home, 0, false});
}

void PtzDock::recall_preset(int index)
{
	enqueue({CmdType::Recall, index, false});
}

void PtzDock::save_preset(int index)
{
	enqueue({CmdType::Save, index, false});
}

void PtzDock::set_status(const QString &text)
{
	status_->setText(text);
}

void PtzDock::apply(const Snapshot &snapshot)
{
	updating_ = true;
	if (!snapshot.connected) {
		status_->setText(snapshot.error.empty() ? tr_key("Status.Missing")
							 : QString::fromUtf8(snapshot.error.c_str()));
		controls_->setEnabled(false);
	} else {
		QString name = snapshot.name.empty() ? tr_key("Dock.Title") : QString::fromUtf8(snapshot.name.c_str());
		if (!snapshot.error.empty())
			status_->setText(name + ": " + QString::fromUtf8(snapshot.error.c_str()));
		else
			status_->setText(name + " — " + tr_key("Status.Connected"));
		controls_->setEnabled(true);

		const ptz::Caps &caps = snapshot.caps;
		bool fixed_speed = caps.pan_tilt != ptz::PanTiltMode::Step && caps.pan_speed_max <= caps.pan_speed_min;
		speed_row_->setVisible(!fixed_speed);
		if (!fixed_speed) {
			int minimum = caps.pan_tilt == ptz::PanTiltMode::Step ? 1 : std::max(1, caps.pan_speed_min);
			int maximum = caps.pan_tilt == ptz::PanTiltMode::Step ? 10
									       : std::max(minimum, caps.pan_speed_max);
			if (speed_->minimum() != minimum || speed_->maximum() != maximum)
				speed_->setRange(minimum, maximum);
			int clamped = std::clamp(speed_value_, minimum, maximum);
			if (speed_->value() != clamped)
				speed_->setValue(clamped);
			if (clamped != speed_value_) {
				std::lock_guard<std::mutex> lock(mutex_);
				speed_value_ = clamped;
				recompute_motion();
			}
		}

		zoom_->setEnabled(caps.zoom_abs);
		if (caps.zoom_abs && caps.zoom_max >= caps.zoom_min) {
			if (zoom_->minimum() != caps.zoom_min || zoom_->maximum() != caps.zoom_max)
				zoom_->setRange(caps.zoom_min, caps.zoom_max);
			if (!zoom_->isSliderDown() && zoom_->value() != caps.zoom_cur)
				zoom_->setValue(caps.zoom_cur);
		}

		autofocus_->setVisible(caps.focus_auto);
		if (caps.focus_auto && autofocus_->isChecked() != caps.focus_auto_on)
			autofocus_->setChecked(caps.focus_auto_on);
		bool manual = !caps.focus_auto || !autofocus_->isChecked();
		focus_near_->setEnabled(manual && (caps.focus_rel || caps.focus_abs));
		focus_far_->setEnabled(manual && (caps.focus_rel || caps.focus_abs));
	}

	if (snapshot.cameras_valid) {
		QSignalBlocker blocker(cameras_);
		uint32_t selected = cameras_->currentData().toUInt();
		cameras_->clear();
		for (const auto &camera : snapshot.cameras) {
			cameras_->addItem(QString::fromUtf8(camera.name.c_str()), camera.location_id);
		}
		int index = cameras_->findData(snapshot.location ? snapshot.location : selected);
		if (index >= 0)
			cameras_->setCurrentIndex(index);
		cameras_->setVisible(snapshot.cameras.size() > 1);
	}
	updating_ = false;
}

void PtzDock::run()
{
	try {
		run_loop();
	} catch (const std::exception &) {
	} catch (...) {
	}
}

void PtzDock::run_loop()
{
	using clock = std::chrono::steady_clock;
	ptz::Camera camera;
	Motion previous;
	bool absolute_zoom = false;
	bool absolute_focus = false;
	auto last_step = clock::now();
	auto last_poll = clock::now();
	auto last_open = clock::now() - std::chrono::seconds(2);
	std::string published_error;
	bool published_ok = false;
	bool published_af = false;
	int published_zoom = -1;

	auto post = [this](Snapshot snapshot) {
		QMetaObject::invokeMethod(
			this, [this, snapshot = std::move(snapshot)] { apply(snapshot); }, Qt::QueuedConnection);
	};

	auto publish = [&](bool include_cameras) {
		Snapshot snapshot;
		snapshot.connected = camera.ok();
		snapshot.name = camera.name();
		snapshot.error = camera.last_error();
		snapshot.location = camera.location_id();
		snapshot.caps = camera.ok() ? camera.caps() : ptz::Caps{};
		if (include_cameras) {
			snapshot.cameras_valid = true;
			snapshot.cameras = ptz::Camera::list();
		}
		published_ok = snapshot.connected;
		published_error = snapshot.error;
		published_zoom = snapshot.connected && snapshot.caps.zoom_abs ? snapshot.caps.zoom_cur : -1;
		published_af = snapshot.connected && snapshot.caps.focus_auto && snapshot.caps.focus_auto_on;
		post(std::move(snapshot));
	};

	while (true) {
		std::vector<Command> commands;
		Motion motion;
		uint32_t location = 0;
		{
			std::unique_lock<std::mutex> lock(mutex_);
			cv_.wait_for(lock, std::chrono::milliseconds(100), [this] {
				return !running_ || motion_dirty_ || !queue_.empty();
			});
			if (!running_)
				break;
			commands.swap(queue_);
			motion = motion_;
			motion_dirty_ = false;
			location = location_;
		}

		bool reopen = false;
		for (const auto &command : commands) {
			if (command.type == CmdType::Reopen)
				reopen = true;
		}
		if (reopen)
			camera.close();

		auto now = clock::now();
		if (!camera.ok()) {
			if (now - last_open < std::chrono::seconds(1) && !reopen)
				continue;
			last_open = now;
			if (!camera.open(location)) {
				if (published_ok || camera.last_error() != published_error)
					publish(true);
				continue;
			}
			absolute_zoom = false;
			absolute_focus = false;
			previous = {};
			publish(true);
		}

		for (const auto &command : commands) {
			bool ok = true;
			switch (command.type) {
			case CmdType::Stop:
				camera.stop_move();
				camera.stop_zoom();
				camera.stop_focus();
				previous = {};
				break;
			case CmdType::Home:
				ok = camera.home();
				break;
			case CmdType::Recall:
				ok = camera.recall_preset(command.a);
				break;
			case CmdType::Save:
				ok = camera.save_preset(command.a);
				break;
			case CmdType::ZoomAbs:
				ok = camera.set_zoom(command.a);
				break;
			case CmdType::Autofocus:
				ok = camera.set_autofocus(command.flag);
				break;
			case CmdType::Reopen:
				break;
			}
			if (!ok || !camera.ok())
				publish(false);
		}
		if (!camera.ok())
			continue;

		bool tick = now - last_step >= std::chrono::milliseconds(150);
		const auto &caps = camera.caps();
		bool moving = motion.pan || motion.tilt;
		bool pan_changed = motion.pan != previous.pan || motion.tilt != previous.tilt ||
				   (moving && motion.speed != previous.speed);
		bool step = caps.pan_tilt == ptz::PanTiltMode::Step;
		if (pan_changed || (tick && step && moving)) {
			if (moving)
				camera.move(motion.pan, motion.tilt, motion.speed);
			else
				camera.stop_move();
		}

		if (motion.zoom != previous.zoom || (tick && absolute_zoom && motion.zoom)) {
			if (!motion.zoom) {
				camera.stop_zoom();
			} else if (!absolute_zoom && camera.zoom(motion.zoom, motion.speed)) {
				absolute_zoom = false;
			} else if (caps.zoom_abs) {
				absolute_zoom = true;
				int step_size = axis_step(caps.zoom_min, caps.zoom_max, caps.zoom_step);
				camera.set_zoom(camera.caps().zoom_cur + motion.zoom * step_size);
			}
		}

		if (motion.focus != previous.focus || (tick && absolute_focus && motion.focus)) {
			if (!motion.focus) {
				camera.stop_focus();
			} else if (!absolute_focus && camera.focus(motion.focus, motion.speed)) {
				absolute_focus = false;
			} else if (camera.caps().focus_abs) {
				absolute_focus = true;
				if (camera.caps().focus_auto_on)
					camera.set_autofocus(false);
				int step_size = axis_step(caps.focus_min, caps.focus_max, caps.focus_step);
				camera.set_focus(camera.caps().focus_cur + motion.focus * step_size);
			}
		}

		if (tick)
			last_step = now;
		previous = motion;

		if (now - last_poll >= std::chrono::milliseconds(500)) {
			last_poll = now;
			if (!camera.refresh()) {
				publish(true);
				continue;
			}
			int zoom = camera.caps().zoom_abs ? camera.caps().zoom_cur : -1;
			bool af = camera.caps().focus_auto && camera.caps().focus_auto_on;
			if (zoom != published_zoom || af != published_af || camera.last_error() != published_error)
				publish(false);
		}
	}

	if (camera.ok()) {
		camera.stop_move();
		camera.stop_zoom();
		camera.stop_focus();
		camera.close();
	}
}
