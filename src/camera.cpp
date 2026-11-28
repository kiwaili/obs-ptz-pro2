#include "camera.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/usb/IOUSBLib.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace ptz {
namespace {

constexpr uint8_t kUsbVideoClass = 0x0e;
constexpr uint8_t kUsbVideoControl = 0x01;
constexpr uint8_t kDescInterface = 0x04;
constexpr uint8_t kDescCsInterface = 0x24;
constexpr uint8_t kVcInputTerminal = 0x02;
constexpr uint8_t kVcExtensionUnit = 0x06;
constexpr uint16_t kIttCamera = 0x0201;

constexpr uint8_t kSetCur = 0x01;
constexpr uint8_t kGetCur = 0x81;
constexpr uint8_t kGetMin = 0x82;
constexpr uint8_t kGetMax = 0x83;
constexpr uint8_t kGetRes = 0x84;
constexpr uint8_t kGetLen = 0x85;
constexpr uint8_t kGetDef = 0x87;

constexpr uint8_t kCtFocusAbsolute = 0x06;
constexpr uint8_t kCtFocusRelative = 0x07;
constexpr uint8_t kCtFocusAuto = 0x08;
constexpr uint8_t kCtZoomAbsolute = 0x0b;
constexpr uint8_t kCtZoomRelative = 0x0c;
constexpr uint8_t kCtPantiltRelative = 0x0e;

constexpr uint8_t kXuPantiltRelative = 0x01;
constexpr uint8_t kXuPreset = 0x02;
constexpr uint8_t kXuResetBoth = 0x03;
constexpr uint8_t kXuSavePreset = 0x04;
constexpr uint8_t kXuGotoPreset = 0x0c;

/* Logitech peripheral extension unit, GUID ffe52d21-8030-4e2c-82d9-f587d00540bd. */
constexpr uint8_t kLogitechGuid[16] = {0x21, 0x2d, 0xe5, 0xff, 0x30, 0x80, 0x2c, 0x4e,
				       0x82, 0xd9, 0xf5, 0x87, 0xd0, 0x05, 0x40, 0xbd};

constexpr uint32_t kRequestTimeoutMs = 500;

LogFn g_log = nullptr;

void log_line(int level, const std::string &message)
{
	if (g_log) {
		g_log(level, message.c_str());
		return;
	}
	if (level >= 1)
		fprintf(stderr, "ptz-pro2: %s\n", message.c_str());
}

std::string hex32(uint32_t value)
{
	char buf[16];
	snprintf(buf, sizeof(buf), "0x%08x", value);
	return buf;
}

uint16_t read_le16(const uint8_t *p)
{
	return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
}

void write_le16(uint8_t *p, uint16_t value)
{
	p[0] = uint8_t(value);
	p[1] = uint8_t(value >> 8);
}

int clamp_speed(int speed, int lo, int hi)
{
	if (lo < 1)
		lo = 1;
	if (hi < lo)
		hi = lo;
	if (speed < lo)
		return lo;
	if (speed > hi)
		return hi;
	return speed;
}

bool read_number(io_service_t service, CFStringRef key, int64_t *out)
{
	CFTypeRef ref = IORegistryEntryCreateCFProperty(service, key, kCFAllocatorDefault, 0);
	if (!ref)
		return false;
	bool ok = CFGetTypeID(ref) == CFNumberGetTypeID() &&
		  CFNumberGetValue((CFNumberRef)ref, kCFNumberSInt64Type, out);
	CFRelease(ref);
	return ok;
}

std::string read_string(io_service_t service, CFStringRef key)
{
	CFTypeRef ref = IORegistryEntryCreateCFProperty(service, key, kCFAllocatorDefault, 0);
	if (!ref)
		return {};
	std::string out;
	if (CFGetTypeID(ref) == CFStringGetTypeID()) {
		char buf[256];
		if (CFStringGetCString((CFStringRef)ref, buf, sizeof(buf), kCFStringEncodingUTF8))
			out = buf;
	}
	CFRelease(ref);
	return out;
}

struct FoundDevice {
	io_service_t service = IO_OBJECT_NULL;
	CameraInfo info;
};

std::vector<FoundDevice> matching_devices()
{
	std::vector<FoundDevice> found;
	io_iterator_t iter = IO_OBJECT_NULL;
	if (IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("IOUSBHostDevice"), &iter) !=
	    KERN_SUCCESS)
		return found;

	while (io_service_t service = IOIteratorNext(iter)) {
		int64_t vendor = 0;
		int64_t product = 0;
		int64_t location = 0;
		if (!read_number(service, CFSTR("idVendor"), &vendor) ||
		    !read_number(service, CFSTR("idProduct"), &product) ||
		    !read_number(service, CFSTR("locationID"), &location) || vendor != kVendorLogitech ||
		    product != kProductPtzPro2) {
			IOObjectRelease(service);
			continue;
		}
		FoundDevice device;
		device.service = service;
		device.info.location_id = uint32_t(location);
		device.info.name = read_string(service, CFSTR("USB Product Name"));
		if (device.info.name.empty())
			device.info.name = "PTZ Pro 2";
		found.push_back(device);
	}
	IOObjectRelease(iter);
	return found;
}

void release_devices(std::vector<FoundDevice> &devices)
{
	for (auto &device : devices) {
		if (device.service)
			IOObjectRelease(device.service);
		device.service = IO_OBJECT_NULL;
	}
}

struct Parsed {
	bool found_vc = false;
	uint8_t vc_interface = 0;
	uint8_t camera_terminal = 0;
	uint8_t extension_unit = 0;
};

Parsed parse_descriptors(const uint8_t *bytes, size_t length)
{
	Parsed parsed;
	bool in_vc = false;
	size_t offset = 0;
	while (offset + 2 <= length) {
		uint8_t len = bytes[offset];
		uint8_t type = bytes[offset + 1];
		if (len < 2 || offset + len > length)
			break;
		if (type == kDescInterface && len >= 6) {
			uint8_t alt = bytes[offset + 3];
			uint8_t klass = bytes[offset + 5];
			uint8_t subclass = len >= 7 ? bytes[offset + 6] : 0;
			in_vc = alt == 0 && klass == kUsbVideoClass && subclass == kUsbVideoControl;
			if (in_vc) {
				parsed.found_vc = true;
				parsed.vc_interface = bytes[offset + 2];
			}
		} else if (in_vc && type == kDescCsInterface && len >= 3) {
			uint8_t subtype = bytes[offset + 2];
			if (subtype == kVcInputTerminal && len >= 6 && parsed.camera_terminal == 0) {
				uint16_t terminal_type = read_le16(bytes + offset + 4);
				if (terminal_type == kIttCamera)
					parsed.camera_terminal = bytes[offset + 3];
			} else if (subtype == kVcExtensionUnit && len >= 20 && parsed.extension_unit == 0) {
				if (memcmp(bytes + offset + 4, kLogitechGuid, sizeof(kLogitechGuid)) == 0)
					parsed.extension_unit = bytes[offset + 3];
			}
		}
		offset += len;
	}
	return parsed;
}

/* Step sizes the PTZ Pro 2's extension unit accepts. Pan uses 1 or 8, tilt uses 1 or 3. */
void logitech_step(int pan_dir, int tilt_dir, bool fast, uint8_t out[4])
{
	memset(out, 0, 4);
	if (pan_dir < 0) {
		out[0] = 0x00;
		out[1] = fast ? 0x08 : 0x01;
	} else if (pan_dir > 0) {
		out[0] = 0xff;
		out[1] = fast ? 0xf7 : 0xfe;
	}
	if (tilt_dir < 0) {
		out[2] = 0x00;
		out[3] = fast ? 0x03 : 0x01;
	} else if (tilt_dir > 0) {
		out[2] = 0xff;
		out[3] = fast ? 0xfc : 0xfe;
	}
}

} /* namespace */

struct Camera::Impl {
	IOUSBDeviceInterface320 **dev = nullptr;
	bool opened = false;
	bool valid = false;
	uint32_t location = 0;
	std::string name;
	std::string error;
	uint8_t vc = 0;
	uint8_t ct_id = 0;
	uint8_t xu_id = 0;
	bool step_available = false;
	Caps caps;

	void fail(const std::string &message)
	{
		error = message;
		log_line(2, message);
	}

	bool transfer(bool inbound, uint8_t request, uint16_t value, uint16_t index, uint8_t *data, uint16_t length,
		      bool quiet)
	{
		if (!valid || !dev)
			return false;
		IOUSBDevRequestTO req = {};
		req.bmRequestType = USBmakebmRequestType(inbound ? kUSBIn : kUSBOut, kUSBClass, kUSBInterface);
		req.bRequest = request;
		req.wValue = value;
		req.wIndex = index;
		req.wLength = length;
		req.pData = data;
		req.noDataTimeout = kRequestTimeoutMs;
		req.completionTimeout = kRequestTimeoutMs;
		IOReturn kr = (*dev)->DeviceRequestTO(dev, &req);
		if (kr == kIOReturnSuccess)
			return true;
		if (kr == kIOReturnNoDevice || kr == kIOReturnNotAttached) {
			valid = false;
			error = "PTZ Pro 2 was unplugged";
			log_line(1, error);
			return false;
		}
		if (!quiet) {
			error = "USB control request failed (" + hex32(kr) + ")";
			log_line(2, error);
		}
		return false;
	}

	bool entity_request(bool inbound, uint8_t request, uint8_t selector, uint8_t entity, uint8_t *data,
			    uint16_t length, bool quiet)
	{
		return transfer(inbound, request, uint16_t(selector) << 8, (uint16_t(entity) << 8) | vc, data, length,
				quiet);
	}

	bool ct(bool inbound, uint8_t request, uint8_t selector, uint8_t *data, uint16_t length, bool quiet)
	{
		if (!ct_id)
			return false;
		return entity_request(inbound, request, selector, ct_id, data, length, quiet);
	}

	bool xu(bool inbound, uint8_t request, uint8_t selector, uint8_t *data, uint16_t length, bool quiet)
	{
		if (!xu_id)
			return false;
		return entity_request(inbound, request, selector, xu_id, data, length, quiet);
	}

	bool get_u16_range(uint8_t selector, int *lo, int *hi, int *step, int *cur, int *def)
	{
		uint8_t raw_lo[2], raw_hi[2], raw_step[2], raw_cur[2], raw_def[2];
		if (!ct(true, kGetMin, selector, raw_lo, 2, true) || !ct(true, kGetMax, selector, raw_hi, 2, true))
			return false;
		*lo = read_le16(raw_lo);
		*hi = read_le16(raw_hi);
		if (*hi < *lo)
			return false;
		if (ct(true, kGetRes, selector, raw_step, 2, true))
			*step = read_le16(raw_step);
		if (*step < 1)
			*step = 1;
		if (cur && ct(true, kGetCur, selector, raw_cur, 2, true))
			*cur = read_le16(raw_cur);
		if (def && ct(true, kGetDef, selector, raw_def, 2, true))
			*def = read_le16(raw_def);
		else if (def)
			*def = *lo;
		return true;
	}

	bool xu_present(uint8_t selector, uint16_t guess_length)
	{
		uint8_t raw_len[2];
		if (xu(true, kGetLen, selector, raw_len, 2, true)) {
			uint16_t n = read_le16(raw_len);
			return n > 0 && n < 64;
		}
		std::vector<uint8_t> cur(guess_length);
		return xu(true, kGetCur, selector, cur.data(), guess_length, true);
	}

	void probe()
	{
		caps = {};
		uint8_t relative[4];
		if (ct(true, kGetCur, kCtPantiltRelative, relative, 4, true) ||
		    ct(true, kGetMax, kCtPantiltRelative, relative, 4, true)) {
			caps.pan_tilt = PanTiltMode::Relative;
			uint8_t lo[4] = {};
			uint8_t hi[4] = {};
			if (ct(true, kGetMin, kCtPantiltRelative, lo, 4, true) &&
			    ct(true, kGetMax, kCtPantiltRelative, hi, 4, true)) {
				caps.pan_speed_min = lo[1] ? lo[1] : 1;
				caps.pan_speed_max = hi[1] ? hi[1] : caps.pan_speed_min;
				caps.tilt_speed_min = lo[3] ? lo[3] : 1;
				caps.tilt_speed_max = hi[3] ? hi[3] : caps.tilt_speed_min;
			}
		}

		step_available = xu_present(kXuPantiltRelative, 4);
		if (caps.pan_tilt == PanTiltMode::None && step_available)
			caps.pan_tilt = PanTiltMode::Step;
		else if (caps.pan_tilt == PanTiltMode::None)
			caps.pan_tilt = PanTiltMode::Relative;

		caps.zoom_abs = get_u16_range(kCtZoomAbsolute, &caps.zoom_min, &caps.zoom_max, &caps.zoom_step,
					      &caps.zoom_cur, &caps.zoom_def);
		uint8_t zoom_rel[3];
		caps.zoom_rel = ct(true, kGetCur, kCtZoomRelative, zoom_rel, 3, true) ||
				ct(true, kGetMax, kCtZoomRelative, zoom_rel, 3, true);

		caps.focus_abs = get_u16_range(kCtFocusAbsolute, &caps.focus_min, &caps.focus_max, &caps.focus_step,
					       &caps.focus_cur, nullptr);
		uint8_t focus_rel[2];
		caps.focus_rel = ct(true, kGetCur, kCtFocusRelative, focus_rel, 2, true);
		uint8_t autofocus = 0;
		if (ct(true, kGetCur, kCtFocusAuto, &autofocus, 1, true)) {
			caps.focus_auto = true;
			caps.focus_auto_on = autofocus != 0;
		}
		caps.presets = xu_present(kXuPreset, 1);
	}

	void shutdown()
	{
		valid = false;
		if (dev) {
			if (opened)
				(*dev)->USBDeviceClose(dev);
			(*dev)->Release(dev);
		}
		dev = nullptr;
		opened = false;
		ct_id = 0;
		xu_id = 0;
		vc = 0;
		step_available = false;
		caps = {};
	}
};

void set_logger(LogFn fn)
{
	g_log = fn;
}

Camera::Camera() : impl_(new Impl) {}

Camera::~Camera()
{
	close();
	delete impl_;
}

std::vector<CameraInfo> Camera::list()
{
	auto devices = matching_devices();
	std::vector<CameraInfo> infos;
	infos.reserve(devices.size());
	for (const auto &device : devices)
		infos.push_back(device.info);
	release_devices(devices);
	return infos;
}

bool Camera::open(uint32_t location_id)
{
	close();
	impl_->error.clear();

	auto devices = matching_devices();
	FoundDevice *chosen = nullptr;
	for (auto &device : devices) {
		if (location_id == 0 || device.info.location_id == location_id) {
			chosen = &device;
			break;
		}
	}
	if (!chosen) {
		release_devices(devices);
		impl_->error = "Logitech PTZ Pro 2 is not connected";
		return false;
	}

	impl_->name = chosen->info.name;
	impl_->location = chosen->info.location_id;
	io_service_t service = chosen->service;
	chosen->service = IO_OBJECT_NULL;
	release_devices(devices);

	IOCFPlugInInterface **plug = nullptr;
	SInt32 score = 0;
	kern_return_t kr = IOCreatePlugInInterfaceForService(service, kIOUSBDeviceUserClientTypeID,
							     kIOCFPlugInInterfaceID, &plug, &score);
	IOObjectRelease(service);
	if (kr != KERN_SUCCESS || !plug) {
		impl_->fail("Could not open a USB user client for the PTZ Pro 2 (" + hex32(kr) + ")");
		return false;
	}

	HRESULT hr = (*plug)->QueryInterface(plug, CFUUIDGetUUIDBytes(kIOUSBDeviceInterfaceID320),
					     (LPVOID *)&impl_->dev);
	(*plug)->Release(plug);
	if (hr != S_OK || !impl_->dev) {
		impl_->dev = nullptr;
		impl_->fail("Could not get the USB device interface for the PTZ Pro 2");
		return false;
	}

	IOReturn ior = (*impl_->dev)->USBDeviceOpen(impl_->dev);
	if (ior != kIOReturnSuccess) {
		impl_->fail("Could not open the PTZ Pro 2 USB device (" + hex32(ior) + ")");
		impl_->shutdown();
		return false;
	}
	impl_->opened = true;

	UInt8 active = 0;
	UInt8 count = 0;
	if ((*impl_->dev)->GetConfiguration(impl_->dev, &active) != kIOReturnSuccess ||
	    (*impl_->dev)->GetNumberOfConfigurations(impl_->dev, &count) != kIOReturnSuccess) {
		impl_->fail("Could not read the PTZ Pro 2 USB configuration");
		impl_->shutdown();
		return false;
	}

	Parsed parsed;
	for (UInt8 index = 0; index < count; index++) {
		IOUSBConfigurationDescriptorPtr cfg = nullptr;
		if ((*impl_->dev)->GetConfigurationDescriptorPtr(impl_->dev, index, &cfg) != kIOReturnSuccess || !cfg)
			continue;
		const auto *raw = reinterpret_cast<const uint8_t *>(cfg);
		uint16_t total = read_le16(raw + 2);
		if (total < 9 || total > 65535)
			continue;
		if (raw[5] != active)
			continue;
		std::vector<uint8_t> copy(raw, raw + total);
		parsed = parse_descriptors(copy.data(), copy.size());
		break;
	}
	if (!parsed.found_vc || !parsed.camera_terminal) {
		impl_->fail("The PTZ Pro 2 has no UVC camera control interface");
		impl_->shutdown();
		return false;
	}

	impl_->vc = parsed.vc_interface;
	impl_->ct_id = parsed.camera_terminal;
	impl_->xu_id = parsed.extension_unit;
	impl_->valid = true;
	impl_->probe();

	const char *mode = "none";
	if (impl_->caps.pan_tilt == PanTiltMode::Relative)
		mode = "relative";
	else if (impl_->caps.pan_tilt == PanTiltMode::Step)
		mode = "step";
	log_line(0, "Opened " + impl_->name + " at " + hex32(impl_->location) + ", pan/tilt " + mode +
			 ", presets " + (impl_->caps.presets ? "yes" : "no"));
	return true;
}

void Camera::close()
{
	if (impl_)
		impl_->shutdown();
}

bool Camera::ok() const
{
	return impl_->valid;
}

const std::string &Camera::name() const
{
	return impl_->name;
}

uint32_t Camera::location_id() const
{
	return impl_->location;
}

const std::string &Camera::last_error() const
{
	return impl_->error;
}

const Caps &Camera::caps() const
{
	return impl_->caps;
}

bool Camera::refresh()
{
	if (!impl_->valid)
		return false;
	if (impl_->caps.zoom_abs) {
		uint8_t raw[2];
		if (!impl_->ct(true, kGetCur, kCtZoomAbsolute, raw, 2, true))
			return impl_->valid;
		impl_->caps.zoom_cur = read_le16(raw);
	}
	if (impl_->caps.focus_auto) {
		uint8_t autofocus = 0;
		if (impl_->ct(true, kGetCur, kCtFocusAuto, &autofocus, 1, true))
			impl_->caps.focus_auto_on = autofocus != 0;
	}
	return impl_->valid;
}

bool Camera::move(int pan_dir, int tilt_dir, int speed)
{
	if (!impl_->valid)
		return false;
	if (pan_dir > 1)
		pan_dir = 1;
	if (pan_dir < -1)
		pan_dir = -1;
	if (tilt_dir > 1)
		tilt_dir = 1;
	if (tilt_dir < -1)
		tilt_dir = -1;

	auto send_relative = [&]() {
		uint8_t data[4] = {};
		int pan_speed = clamp_speed(speed, impl_->caps.pan_speed_min, impl_->caps.pan_speed_max);
		int tilt_speed = clamp_speed(speed, impl_->caps.tilt_speed_min, impl_->caps.tilt_speed_max);
		if (pan_dir > 0) {
			data[0] = 1;
			data[1] = uint8_t(pan_speed);
		} else if (pan_dir < 0) {
			data[0] = 0xff;
			data[1] = uint8_t(pan_speed);
		}
		if (tilt_dir > 0) {
			data[2] = 1;
			data[3] = uint8_t(tilt_speed);
		} else if (tilt_dir < 0) {
			data[2] = 0xff;
			data[3] = uint8_t(tilt_speed);
		}
		return impl_->ct(false, kSetCur, kCtPantiltRelative, data, 4, false);
	};

	auto send_step = [&]() {
		bool fast = speed >= 5;
		uint8_t data[4];
		logitech_step(pan_dir, tilt_dir, fast, data);
		return impl_->xu(false, kSetCur, kXuPantiltRelative, data, 4, false);
	};

	if (impl_->caps.pan_tilt == PanTiltMode::Step)
		return send_step();

	if (send_relative())
		return true;
	if (!impl_->valid || !impl_->step_available)
		return false;
	impl_->caps.pan_tilt = PanTiltMode::Step;
	log_line(1, "Relative pan/tilt was rejected; using Logitech step commands");
	return send_step();
}

bool Camera::stop_move()
{
	if (!impl_->valid)
		return false;
	if (impl_->caps.pan_tilt == PanTiltMode::Step)
		return true;
	uint8_t data[4] = {};
	return impl_->ct(false, kSetCur, kCtPantiltRelative, data, 4, false);
}

bool Camera::zoom(int dir, int speed)
{
	if (!impl_->valid)
		return false;
	if (!impl_->caps.zoom_rel && impl_->caps.zoom_abs)
		return false;
	uint8_t data[3] = {};
	if (dir > 0)
		data[0] = 1;
	else if (dir < 0)
		data[0] = 0xff;
	data[1] = 1;
	int zoom_speed = speed < 1 ? 1 : speed > 10 ? 10 : speed;
	data[2] = uint8_t(zoom_speed);
	if (impl_->ct(false, kSetCur, kCtZoomRelative, data, 3, false)) {
		impl_->caps.zoom_rel = true;
		return true;
	}
	impl_->caps.zoom_rel = false;
	return false;
}

bool Camera::stop_zoom()
{
	if (!impl_->valid || !impl_->caps.zoom_rel)
		return impl_->valid;
	uint8_t data[3] = {};
	return impl_->ct(false, kSetCur, kCtZoomRelative, data, 3, false);
}

bool Camera::set_zoom(int value)
{
	if (!impl_->valid || !impl_->caps.zoom_abs)
		return false;
	if (value < impl_->caps.zoom_min)
		value = impl_->caps.zoom_min;
	if (value > impl_->caps.zoom_max)
		value = impl_->caps.zoom_max;
	uint8_t data[2];
	write_le16(data, uint16_t(value));
	if (!impl_->ct(false, kSetCur, kCtZoomAbsolute, data, 2, false))
		return false;
	impl_->caps.zoom_cur = value;
	return true;
}

bool Camera::focus(int dir, int speed)
{
	if (!impl_->valid)
		return false;
	if (impl_->caps.focus_auto && impl_->caps.focus_auto_on)
		set_autofocus(false);
	if (impl_->caps.focus_rel || !impl_->caps.focus_abs) {
		uint8_t data[2] = {};
		if (dir < 0)
			data[0] = 1;
		else if (dir > 0)
			data[0] = 0xff;
		int focus_speed = speed < 1 ? 1 : speed > 10 ? 10 : speed;
		data[1] = uint8_t(focus_speed);
		if (impl_->ct(false, kSetCur, kCtFocusRelative, data, 2, true)) {
			impl_->caps.focus_rel = true;
			return true;
		}
		impl_->caps.focus_rel = false;
	}
	return false;
}

bool Camera::stop_focus()
{
	if (!impl_->valid || !impl_->caps.focus_rel)
		return impl_->valid;
	uint8_t data[2] = {};
	return impl_->ct(false, kSetCur, kCtFocusRelative, data, 2, false);
}

bool Camera::set_focus(int value)
{
	if (!impl_->valid || !impl_->caps.focus_abs)
		return false;
	if (value < impl_->caps.focus_min)
		value = impl_->caps.focus_min;
	if (value > impl_->caps.focus_max)
		value = impl_->caps.focus_max;
	uint8_t data[2];
	write_le16(data, uint16_t(value));
	if (!impl_->ct(false, kSetCur, kCtFocusAbsolute, data, 2, false))
		return false;
	impl_->caps.focus_cur = value;
	return true;
}

bool Camera::set_autofocus(bool enabled)
{
	if (!impl_->valid || !impl_->caps.focus_auto)
		return false;
	uint8_t data = enabled ? 1 : 0;
	if (!impl_->ct(false, kSetCur, kCtFocusAuto, &data, 1, false))
		return false;
	impl_->caps.focus_auto_on = enabled;
	return true;
}

bool Camera::home()
{
	if (!impl_->valid)
		return false;
	bool ok = true;
	if (impl_->caps.presets) {
		uint8_t value = kXuResetBoth;
		ok = impl_->xu(false, kSetCur, kXuPreset, &value, 1, false);
	} else if (impl_->xu_id) {
		uint8_t value = kXuResetBoth;
		ok = impl_->xu(false, kSetCur, kXuPreset, &value, 1, true);
		if (ok)
			impl_->caps.presets = true;
	}
	if (impl_->caps.zoom_abs)
		ok = set_zoom(impl_->caps.zoom_def) && ok;
	return ok && impl_->valid;
}

bool Camera::recall_preset(int index)
{
	if (!impl_->valid || index < 1 || index > 8)
		return false;
	uint8_t value = uint8_t(kXuGotoPreset + (index - 1));
	if (!impl_->xu(false, kSetCur, kXuPreset, &value, 1, false))
		return false;
	impl_->caps.presets = true;
	return true;
}

bool Camera::save_preset(int index)
{
	if (!impl_->valid || index < 1 || index > 8)
		return false;
	uint8_t value = uint8_t(kXuSavePreset + (index - 1));
	if (!impl_->xu(false, kSetCur, kXuPreset, &value, 1, false))
		return false;
	impl_->caps.presets = true;
	return true;
}

} /* namespace ptz */
