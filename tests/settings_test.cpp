// SkyrimFPV.ini and the calibration file, through the real Windows functions. Runs on Windows (or Wine).
#include "Config.h"
#include "Controls.h"
#include "check.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace sf;
namespace fs = std::filesystem;

namespace
{
	void Write(const char* a_file, const std::string& a_text) { std::ofstream(a_file, std::ios::binary) << a_text; }

	// Without spaces: Wine's version of these functions leaves them out when it saves a file.
	std::string Read(const char* a_file)
	{
		std::ifstream in(a_file, std::ios::binary);
		std::string text{ std::istreambuf_iterator<char>(in), {} };
		std::erase(text, ' ');
		return text;
	}

	const Config& Load(const std::string& a_ini, const std::string& a_calibration = {})
	{
		fs::remove("test_Calibration.ini");
		Write("test.ini", a_ini);
		if (!a_calibration.empty())
			Write("test_Calibration.ini", a_calibration);
		LoadConfig("test.ini");
		return GetConfig();
	}

	bool Same(double a, double b) { return std::fabs(a - b) < 1e-9; }
}

int main(int argc, char** argv)
{
	// In a folder of its own, with a name that doesn't fit in 8-bit characters: game folders can have those.
	const std::string shipped = argc > 1 ? fs::absolute(argv[1]).string() : "";
	const auto folder = fs::temp_directory_path() / L"SkyrimFPV \u0416\u65e5";
	fs::create_directory(folder);
	fs::current_path(folder);

	const Config defaults{};
	{
		fs::remove("nothing.ini");
		LoadConfig("nothing.ini");
		const auto& c = GetConfig();
		CHECK(c.joystickName == defaults.joystickName && Same(c.weaponRangeMeters, 300) && !c.calibrated && c.rollView, "no file: the defaults");
	}
	{
		const Config c = Load("[Input]\r\nJoystickName = Boxer, Pocket ; mine\r\nAllowGamepadFallback = yes\r\nRollAxis = 5\r\nRollInvert = 1\r\n"
							 "DetonateSwitch = Button:3\r\nAbortSwitch = axis:4:low\r\n[Rates]\r\nRollSuperRate = 0.65\r\n[Spell]\r\nWeaponRangeMeters = 150   ; short\r\n"
							 "KamikazeSpell = Skyrim.esm|0x012345\r\nLandingEffect = none\r\n[Camera]\r\nRollView = 0\r\n");
		CHECK(c.joystickName == "Boxer, Pocket" && c.allowGamepadFallback && c.roll.index == 5 && c.roll.invert, "text, yes/no and numbers, with comments after them");
		CHECK(c.trigger.kind == SwitchSource::Kind::kButton && c.trigger.index == 3, "a button as the trigger, in any case");
		CHECK(c.abort.kind == SwitchSource::Kind::kAxis && c.abort.index == 4 && c.abort.on < 0, "a switch that's on when low");
		CHECK(Same(c.flight.roll.superRate, 0.65) && Same(c.weaponRangeMeters, 150) && c.kamikazeSpell == "Skyrim.esm|0x012345" && c.landingEffect == "none" && !c.rollView,
			"every section is read");
	}
	{
		const Config c = Load("[Quad]\r\nMassKg = 0\r\nMotorResponse = 0\r\nMaxThrustN = lots\r\nGravity = nan\r\n[Rates]\r\nYawSuperRate = 5\r\n[Input]\r\nRollRange = 0\r\n"
							 "ThrottleAxis = 99\r\n[Spell]\r\nBlasterFireRate = -3\r\nMaxRangeMeters = 1e999\r\n");
		CHECK(c.flight.massKg > 0 && c.flight.motorTau > 0 && Same(c.flight.maxThrustN, defaults.flight.maxThrustN) && Same(c.flight.gravity, 9.81),
			"nonsense numbers can't stop the drone from existing");
		CHECK(c.flight.yaw.superRate < 1.0 && std::fabs(c.roll.range) > 0 && c.throttle.index < 8 && c.blasterFireRate > 0 && std::isfinite(c.maxRangeMeters),
			"or divide by zero");
		FlightModel fm;
		fm.params = c.flight;
		fm.Reset({ 0, 0, 10 }, 1);
		fm.armed = true;
		for (int i = 0; i < 600; ++i)
			fm.Step({ 1, 1, 1, 1 }, 1.0 / 60);
		CHECK(std::isfinite(fm.state.pos.Length()) && std::isfinite(fm.state.q.w), "it still flies on those settings");
	}

	// The wizard's result is written, used at once, and read back the same.
	{
		auto& c = GetConfig();
		Load("[Input]\r\nCalibrate = 1\r\nRollDeadband = 0.03\r\nRollInvert = 1\r\n");
		CHECK(c.calibrate && !c.calibrated, "asked for in the INI: the wizard runs on the next cast");
		SaveCalibration({ 0, false, 0.01, 0.004, 0.996 }, { 1, false, 0.01, -0.002, -0.998 }, { 4, false, 0.01, 0.001, 1.0 }, { 3, false, 0.01, -0.997, 1.995 },
			{ SwitchSource::Kind::kAxis, 5, 0.998, -0.998 });
		CHECK(!c.calibrate && c.calibrated && c.roll.index == 0 && !c.roll.invert && Same(c.roll.deadband, 0.03), "it's used at once, with the deadband from the INI");
		LoadConfig("test.ini");
		CHECK(!c.calibrate && c.calibrated && c.throttle.index == 3 && Same(c.throttle.center, -0.997) && Same(c.throttle.range, 1.995) && c.pitch.range < 0 && !c.roll.invert,
			"it's the same after a restart, and the wizard doesn't run again");
		CHECK(c.trigger.kind == SwitchSource::Kind::kAxis && c.trigger.index == 5 && Same(c.trigger.on, 1.0) && Same(c.trigger.off, -1.0), "with the trigger");
		CHECK(Read("test.ini").find("Calibrate=0") != std::string::npos && Read("test.ini").find("RollDeadband=0.03") != std::string::npos,
			"and the rest of the INI keeps its settings");
	}
	// What the settings screen changes goes into the same file, and nothing else in it does.
	{
		Load("; My own notes\r\n[Camera]\r\n; leans with the drone\r\nRollView = 1\r\nFieldOfView = 0\r\n[Quad]\r\nCameraUptiltDeg = 25\r\nMassKg = 0.7\r\n");
		SaveSetting("Quad", "CameraUptiltDeg", "38");
		SaveSetting("Camera", "FieldOfView", "95");
		SaveSetting("Rates", "RollExpo", "0.15");
		LoadConfig("test.ini");
		const auto& c = GetConfig();
		CHECK(Same(c.flight.cameraUptiltDeg, 38) && Same(c.fieldOfView, 95) && Same(c.flight.roll.expo, 0.15), "a setting changed in the game is there after a restart");
		const auto text = Read("test.ini");
		CHECK(Same(c.flight.massKg, 0.7) && c.rollView && text.find(";Myownnotes") != std::string::npos && text.find(";leanswiththedrone") != std::string::npos,
			"...and the rest of the file is as it was, comments too");
		CHECK(Same(Load("[Camera]\r\nFieldOfView = 500\r\n").fieldOfView, 150) && Same(Load("[Camera]\r\nFieldOfView = 12\r\n").fieldOfView, 30) &&
				  Same(Load("[Camera]\r\nFieldOfView = -3\r\n").fieldOfView, 0),
			"a field of view nobody can fly with isn't used");
	}
	// Older builds could "calibrate" a radio before it had sent anything: throttle at rest exactly 0.
	{
		const Config c = Load("", "[Input]\r\nThrottleAxis=3\r\nThrottleCenter=0.0000\r\nThrottleRange=1.0000\r\n[Calibration]\r\nDone=1\r\n");
		CHECK(!c.calibrated, "a calibration from before the radio had sent anything is not trusted");
	}
	{
		const Config c = Load("", "[Input]\r\nThrottleAxis=2\r\nThrottleInvert=0\r\nThrottleCenter=-0.9990\r\nThrottleRange=1.9980\r\nDetonateSwitch=axis:5:on=1.00:off=-1.00\r\n[Calibration]\r\nDone=1\r\n");
		CHECK(c.calibrated && c.throttle.index == 2 && c.trigger.index == 5, "a good one from an older build still works");
	}

	// The INI that ships says exactly what the mod does without it.
	if (!shipped.empty()) {
		fs::current_path(fs::path(shipped).parent_path());
		LoadConfig("SkyrimFPV.ini");
		const auto& c = GetConfig();
		const auto& f = c.flight;
		const auto& d = defaults.flight;
		CHECK(c.joystickName == defaults.joystickName && c.kamikazeSpell == defaults.kamikazeSpell && c.blasterFallbackSpell == defaults.blasterFallbackSpell &&
				  !c.calibrate && c.giveSpellOnLoad && c.showSticks && c.rollView && Same(c.weaponRangeMeters, defaults.weaponRangeMeters) &&
				  Same(c.blasterFireRate, defaults.blasterFireRate) && Same(c.launchHeightMeters, defaults.launchHeightMeters) &&
				  Same(c.launchForwardMeters, defaults.launchForwardMeters) && Same(c.collisionGraceSeconds, defaults.collisionGraceSeconds) &&
				  Same(f.massKg, d.massKg) && Same(f.maxThrustN, d.maxThrustN) && Same(f.motorTau, d.motorTau) && Same(f.rateTau, d.rateTau) &&
				  Same(f.dragQuad.x, d.dragQuad.x) && Same(f.dragQuad.y, d.dragQuad.y) && Same(f.dragQuad.z, d.dragQuad.z) && Same(f.dragLinear, d.dragLinear) &&
				  Same(f.roll.superRate, d.roll.superRate) && Same(f.yaw.rcRate, d.yaw.rcRate) && Same(f.cameraUptiltDeg, d.cameraUptiltDeg) &&
				  Same(f.throttleMid, d.throttleMid) && Same(f.idleThrottle, d.idleThrottle) && c.pitch.invert == defaults.pitch.invert &&
				  Same(c.roll.deadband, defaults.roll.deadband) && c.trigger.kind == SwitchSource::Kind::kNone,
			"SkyrimFPV.ini matches the built-in defaults");
	}

	fs::current_path(fs::temp_directory_path());
	fs::remove_all(folder);
	return Finish();
}
