// The radio: calibration wizard, sticks, switches and the trigger. No radio, Windows or Skyrim needed.
#include "Calibration.h"
#include "Controls.h"
#include "Trigger.h"
#include "check.h"

#include <cmath>
#include <functional>
#include <random>
#include <string>

using namespace sf;

namespace
{
	constexpr double kFrame = 1.0 / 60;

	// An ExpressLRS module in Bluetooth joystick mode: channel -> axis or button, with a little noise.
	struct FakeRadio
	{
		double ch[9]{ 0, 0, 0, -1, 0, -1, -1, -1, -1 };  // 1 roll, 2 pitch, 3 throttle, 4 yaw, 5-8 switches
		std::uint32_t buttons{ 0 };
		double noise{ 0.004 };
		bool sending{ true };
		std::mt19937 rng{ 3 };

		input::RawState Read()
		{
			input::RawState s;
			s.connected = true;
			s.deviceName = "ExpressLRS Joystick";
			if (!sending)
				return s;
			std::uniform_real_distribution<double> jitter(-noise, noise);
			const int channel[input::kNumAxes] = { 1, 2, 5, 3, 4, 6, 7, 8 };  // X Y Z Rx Ry Rz Slider1 Slider2
			for (int i = 0; i < input::kNumAxes; ++i)
				s.axes[i] = std::clamp(ch[channel[i]] + jitter(rng), -1.0, 1.0);
			s.buttons = buttons;
			return s;
		}
	};

	bool Has(const std::string& a_text, const char* a_part) { return a_text.find(a_part) != std::string::npos; }

	// Someone who does what the screen says, a moment after it says so.
	struct Pilot
	{
		FakeRadio& radio;
		std::function<void(FakeRadio&, bool)> trigger;  // flips it; empty = they wait it out
		double direction[5]{ 0, 1, -1, 1, 1 };          // what "up" and "right" do to channels 1-4
		bool throttleForgotten{ false };                // leaves it up at first...
		bool pullsDown{ false };                        // ...and then does the only thing left: pulls it down
		bool told{ false };
		std::string seen{};
		double since{ 0 };

		void Follow(const std::string& a_prompt)
		{
			since = a_prompt == seen ? since + kFrame : 0;
			seen = a_prompt;
			if (since < 0.5)
				return;
			auto& ch = radio.ch;
			const bool toldTwice = told = told || Has(a_prompt, "wasn't");
			const bool wrongWay = pullsDown && !toldTwice;
			if (Has(a_prompt, "all the way DOWN"))
				ch[3] = throttleForgotten && !toldTwice ? direction[3] * 0.9 : -direction[3];
			else if (Has(a_prompt, "THROTTLE: push"))
				ch[3] = wrongWay ? -direction[3] : direction[3];
			else if (Has(a_prompt, "THROTTLE back DOWN"))
				ch[3] = -direction[3];
			else if (Has(a_prompt, "YAW"))
				ch[4] = direction[4];
			else if (Has(a_prompt, "PITCH"))
				ch[2] = direction[2];
			else if (Has(a_prompt, "ROLL"))
				ch[1] = direction[1];
			else if (Has(a_prompt, "return to CENTER"))
				ch[1] = ch[2] = ch[4] = 0;
			else if (Has(a_prompt, "TRIGGER switch ON") && trigger)
				trigger(radio, true);
			else if (Has(a_prompt, "back OFF"))
				trigger(radio, false);
		}
	};

	struct Outcome
	{
		Calibration::State state;
		double seconds;
		Config config;
	};

	Outcome Calibrate(FakeRadio& a_radio, Pilot a_pilot)
	{
		Calibration wizard;
		Outcome out{ Calibration::State::kRunning, 0, {} };
		for (; out.state == Calibration::State::kRunning && out.seconds < 300; out.seconds += kFrame) {
			a_pilot.Follow(wizard.Prompt());
			out.state = wizard.Update(a_radio.Read(), kFrame);
		}
		const auto& r = wizard.GetResult();
		out.config.roll = r.roll;
		out.config.pitch = r.pitch;
		out.config.yaw = r.yaw;
		out.config.throttle = r.throttle;
		out.config.trigger = r.trigger;
		return out;
	}

	void CheckSticks(const char* a_name, const Outcome& a_out, FakeRadio& a_radio, const double (&a_direction)[5])
	{
		const auto at = [&](double roll, double pitch, double throttle, double yaw) {
			a_radio.ch[1] = roll * a_direction[1];
			a_radio.ch[2] = pitch * a_direction[2];
			a_radio.ch[3] = (throttle * 2 - 1) * a_direction[3];
			a_radio.ch[4] = yaw * a_direction[4];
			const auto s = ReadControls(a_radio.Read(), a_out.config).sticks;
			return std::max({ std::fabs(s.roll - roll), std::fabs(s.pitch - pitch), std::fabs(s.throttle - throttle), std::fabs(s.yaw - yaw) });
		};
		double worst = 0;
		for (const double v : { -1.0, -0.5, 0.0, 0.5, 1.0 })
			worst = std::max({ worst, at(v, 0, 0, 0), at(0, v, 0, 0), at(0, 0, (v + 1) / 2, 0), at(0, 0, 0, v) });
		CHECK(a_out.state == Calibration::State::kDone && worst < 0.03, "%s: every stick reads right to within %.1f%% (took %.0f s)", a_name, worst * 100,
			a_out.seconds);
	}
}

int main()
{
	const auto flipAxis = [](int a_channel, double a_on, double a_off) {
		return [=](FakeRadio& r, bool on) { r.ch[a_channel] = on ? a_on : a_off; };
	};

	// The usual: a two-way switch on channel 6
	{
		FakeRadio radio;
		Pilot pilot{ radio, flipAxis(6, 1, -1) };
		const auto out = Calibrate(radio, pilot);
		CheckSticks("ELRS, trigger on channel 6", out, radio, pilot.direction);
		const auto trigger = [&](double v) {
			radio.ch[6] = v;
			return ReadControls(radio.Read(), out.config).trigger;
		};
		CHECK(trigger(1) && !trigger(-1), "the switch they flipped is the trigger");
		CHECK(!trigger(-0.05) && trigger(0.05), "it changes over halfway");
	}
	// A three-way switch: from its middle position, and resting up
	{
		FakeRadio radio;
		radio.ch[7] = 1;
		Pilot pilot{ radio, flipAxis(7, 0, 1) };
		const auto out = Calibrate(radio, pilot);
		radio.ch[7] = 0;
		const bool middle = ReadControls(radio.Read(), out.config).trigger;
		radio.ch[7] = -1;
		const bool down = ReadControls(radio.Read(), out.config).trigger;
		radio.ch[7] = 1;
		CHECK(middle && down && !ReadControls(radio.Read(), out.config).trigger, "a three-way switch that rests up and triggers from the middle");
	}
	// Channels 9 and up are buttons. One of them is already on.
	{
		FakeRadio radio;
		radio.buttons = 0b100;
		Pilot pilot{ radio, [](FakeRadio& r, bool on) { r.buttons = on ? 0b101 : 0b100; } };
		const auto out = Calibrate(radio, pilot);
		radio.buttons = 0b101;
		const bool on = ReadControls(radio.Read(), out.config).trigger;
		radio.buttons = 0b100;
		CHECK(on && !ReadControls(radio.Read(), out.config).trigger, "a button as the trigger, with another one stuck on");
	}
	// Every direction reversed
	{
		FakeRadio radio;
		Pilot pilot{ radio, flipAxis(5, -1, 1) };
		for (double& d : pilot.direction)
			d = -d;
		radio.ch[3] = 1;
		radio.ch[5] = 1;
		CheckSticks("every channel reversed", Calibrate(radio, pilot), radio, pilot.direction);
	}
	// No trigger: waiting skips it
	{
		FakeRadio radio;
		Pilot pilot{ radio, {} };
		const auto out = Calibrate(radio, pilot);
		CHECK(out.state == Calibration::State::kDone && out.config.trigger.kind == SwitchSource::Kind::kNone, "waiting skips the trigger");
		CHECK(!ReadControls(radio.Read(), out.config).trigger, "and then nothing is one");
	}
	// Throttle left up at the start: it asks again instead of saving nonsense
	{
		FakeRadio radio;
		Pilot pilot{ radio, flipAxis(6, 1, -1) };
		pilot.throttleForgotten = true;
		CheckSticks("throttle left up at first", Calibrate(radio, pilot), radio, pilot.direction);
		radio = {};
		pilot.pullsDown = true;
		CheckSticks("...and then pulled down instead of up", Calibrate(radio, pilot), radio, pilot.direction);
	}
	// Nobody there
	{
		FakeRadio radio;
		Calibration wizard;
		double t = 0;
		auto state = Calibration::State::kRunning;
		for (; state == Calibration::State::kRunning && t < 300; t += kFrame)
			state = wizard.Update(radio.Read(), kFrame);
		CHECK(state == Calibration::State::kGivenUp && t < 100, "gives up after %.0f s without anyone", t);
	}

	// What one real radio did: DirectInput says "all centered" until the first packet. That used to look like
	// half throttle and a trigger that was off, which armed a Kamikaze whose switch had been left on.
	{
		FakeRadio radio;
		radio.ch[6] = 1;  // left on from the last flight
		Config cfg;
		cfg.throttle = { 3, false, 0.01, -1, 2 };
		cfg.trigger = { SwitchSource::Kind::kAxis, 5, 1, -1 };
		TriggerGate gate;
		input::RawState last;
		bool fired = false, live = false;
		radio.sending = false;
		for (int i = 0; i < 60; ++i) {
			auto s = radio.Read();
			input::KeepReal(s, last);
			live = live || s.live;
			fired = fired || gate.Update(s.live && !s.stale, ReadControls(s, cfg).trigger, kFrame);
		}
		CHECK(!live && !fired && !gate.Ready(), "a radio that hasn't sent anything yet is not listened to");
		radio.sending = true;
		for (int i = 0; i < 600; ++i) {
			auto s = radio.Read();
			input::KeepReal(s, last);
			fired = fired || gate.Update(s.live && !s.stale, ReadControls(s, cfg).trigger, kFrame);
		}
		CHECK(!fired, "a trigger left on from the last flight does nothing");
		const auto press = [&](double v, int frames) {
			radio.ch[6] = v;
			bool on = false;
			for (int i = 0; i < frames; ++i) {
				auto s = radio.Read();
				input::KeepReal(s, last);
				on = gate.Update(s.live && !s.stale, ReadControls(s, cfg).trigger, kFrame);
			}
			return on;
		};
		CHECK(!press(-1, 1) && !press(1, 10), "one stray reading doesn't arm it");
		CHECK(!press(-1, 8) && press(1, 1), "flipped off and on, it fires on the first frame");

		// The Steam overlay opens mid-flight: the same "all centered", but there's a last real reading.
		radio.ch[3] = 0.4;
		press(-1, 5);
		radio.sending = false;
		auto s = radio.Read();
		input::KeepReal(s, last);
		CHECK(s.live && s.stale && std::fabs(ReadControls(s, cfg).sticks.throttle - 0.7) < 0.01, "silence mid-flight keeps the last throttle");
	}

	// Sticks
	{
		AxisMap m{ 0, false, 0.1 };
		input::RawState s;
		s.axes[0] = 0.09;
		const double inside = StickValue(s, m);
		s.axes[0] = 0.11;
		const double edge = StickValue(s, m);
		s.axes[0] = -1.0;
		CHECK(inside == 0 && edge > 0 && edge < 0.02 && StickValue(s, m) == -1.0, "the deadband has no jump at its edge and still reaches full stick");
		m.index = 9;
		CHECK(StickValue(s, m) == 0, "an axis that doesn't exist reads as centered");
	}
	// The Deck's own sticks have nothing to do with the radio's calibration.
	{
		Config cfg;
		cfg.roll = { 5, true, 0.01, 0.3, -0.7 };
		cfg.throttle = { 6, true, 0.01, 0.9, -1.9 };
		input::RawState pad;
		pad.connected = pad.live = pad.isGamepad = true;
		pad.axes[0] = 1;   // right stick right
		pad.axes[1] = -1;  // right stick forward
		pad.axes[2] = 1;   // left stick up
		pad.axes[3] = -1;  // left stick left
		pad.buttons = 0x0200;
		const auto c = ReadControls(pad, cfg);
		CHECK(c.sticks.roll == 1 && c.sticks.pitch == 1 && c.sticks.throttle == 1 && c.sticks.yaw == -1 && c.trigger && !c.abort,
			"a gamepad flies on its own layout");
	}
	{
		Controls last{ { 0.5, -0.5, 1, 0.6 }, true, true };
		const auto held = HandsOff(last, true), off = HandsOff(last, false);
		CHECK(held.sticks.roll == 0 && held.sticks.throttle == 0.6 && !held.trigger && off.sticks.throttle == 0, "signal lost: level hands, then motors off");
	}

	return Finish();
}
