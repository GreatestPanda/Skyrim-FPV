#include "Calibration.h"

#include <algorithm>
#include <cmath>

namespace sf
{
	namespace
	{
		constexpr double kReadSeconds = 1.0;     // to read the first prompt
		constexpr double kSampleSeconds = 1.5;   // sampling where everything rests
		constexpr double kHoldSeconds = 0.8;     // a stick or switch has to stay put this long
		constexpr double kMoved = 0.5;           // of an axis' -1..1
		constexpr double kBack = 0.25;           // this close to rest counts as let go
		constexpr double kLetGoTimeout = 8.0;
		constexpr double kSkipTrigger = 12.0;
		constexpr double kNothingMoves = 10.0;   // told to push the throttle up, but it's up already
		constexpr double kGiveUp = 90.0;         // nobody there
		constexpr double kFullTravel = 1.2;      // the throttle runs end to end, so about 2
		constexpr double kCentered = 0.35;        // the other sticks rest near 0
		constexpr int kMaxRestarts = 2;          // then take what the radio gives
		constexpr const char* kNotDown = "The throttle wasn't down. ";
	}

	void Calibration::NextStep()
	{
		_step = static_cast<Step>(_step + 1);
		_letGo = false;
		_found = -1;
		_hold = 0;
		_timer = 0;
	}

	void Calibration::StartOver(const char* a_why)
	{
		const int restarts = _restarts + 1;
		*this = {};
		_restarts = restarts;
		_why = a_why;
	}

	std::string Calibration::Prompt() const
	{
		if (_letGo) {
			switch (_step) {
			case kThrottle:
				return "Got it. Now bring the THROTTLE back DOWN";
			case kTrigger:
				return (_found >= kFirstButton ? "Trigger is button " + std::to_string(_found - kFirstButton) :
												 "Trigger is axis " + std::to_string(_found)) +
				       ". Flip it back OFF";
			default:
				return "Got it. Let the stick return to CENTER";
			}
		}
		switch (_step) {
		case kRest:
			return _why + "Throttle all the way DOWN, let go of the other stick";
		case kThrottle:
			return "THROTTLE: push the left stick all the way UP and hold";
		case kYaw:
			return "YAW: push the left stick fully RIGHT and hold";
		case kPitch:
			return "PITCH: push the right stick fully FORWARD and hold";
		case kRoll:
			return "ROLL: push the right stick fully RIGHT and hold";
		case kTrigger:
			return "Flip your TRIGGER switch ON and leave it on, or wait to skip";
		default:
			return "Calibration saved!";
		}
	}

	float Calibration::Progress() const
	{
		const double p = _step == kRest ? (_timer - kReadSeconds) / kSampleSeconds : _hold / kHoldSeconds;
		return static_cast<float>(std::clamp(p, 0.0, 1.0));
	}

	// Stores what the held candidate turned out to be, or starts over if the numbers can't be right.
	void Calibration::Record()
	{
		if (_step == kTrigger) {
			auto& t = _result.trigger;
			if (_found >= kFirstButton) {
				t = { SwitchSource::Kind::kButton, _found - kFirstButton };
			} else {
				t = { SwitchSource::Kind::kAxis, _found, _peak, _rest[_found] };
				_used[_found] = true;
			}
			return;
		}
		const double rest = _rest[_found];
		if (_restarts < kMaxRestarts) {
			if (_step == kThrottle && std::fabs(_peak - rest) < kFullTravel)
				return StartOver(kNotDown);
			if (_step != kThrottle && std::fabs(rest) > kCentered)
				return StartOver("A stick wasn't centered. ");
		}
		AxisMap m{};
		m.index = _found;
		m.center = rest;
		m.range = _peak - rest;
		(_step == kThrottle ? _result.throttle :
		 _step == kYaw      ? _result.yaw :
		 _step == kPitch    ? _result.pitch :
							  _result.roll) = m;
		_used[_found] = true;
	}

	Calibration::State Calibration::Update(const input::RawState& a_in, double a_dt)
	{
		if (_step == kFinished)
			return State::kDone;
		_timer += a_dt;
		_idle += a_dt;
		if (_idle > kGiveUp)
			return State::kGivenUp;

		if (_step == kRest) {
			if (_timer < kReadSeconds)
				return State::kRunning;
			for (int i = 0; i < input::kNumAxes; ++i)
				_sum[i] += a_in.axes[i];
			++_samples;
			if (_timer >= kReadSeconds + kSampleSeconds) {
				for (int i = 0; i < input::kNumAxes; ++i)
					_rest[i] = _sum[i] / _samples;
				_restButtons = a_in.buttons;
				NextStep();
			}
			return State::kRunning;
		}

		if (_letGo) {
			const bool back = _found >= kFirstButton ? !(a_in.buttons & (1u << (_found - kFirstButton))) :
			                                           std::fabs(a_in.axes[_found] - _rest[_found]) < kBack;
			if (back)
				NextStep();
			else if (_timer > kLetGoTimeout && _step == kThrottle && _restarts < kMaxRestarts)
				StartOver(kNotDown);  // told to bring it down, and it's nowhere near where "down" was: upside down
			else if (_timer > kLetGoTimeout)
				NextStep();
			return _step == kFinished ? State::kDone : State::kRunning;
		}

		if (_step == kTrigger && _timer < 0.4) {
			// Where the switches are right now is "off", even if they've moved since the wizard began.
			for (int i = 0; i < input::kNumAxes; ++i)
				if (!_used[i])
					_rest[i] = a_in.axes[i];
			_restButtons = a_in.buttons;
			return State::kRunning;
		}

		// The input that has moved the furthest from rest: an axis not yet used, or (for the trigger) a button.
		int best = -1;
		double furthest = kMoved;
		for (int i = 0; i < input::kNumAxes; ++i) {
			const double d = std::fabs(a_in.axes[i] - _rest[i]);
			if (!_used[i] && d > furthest) {
				furthest = d;
				best = i;
			}
		}
		if (const std::uint32_t pressed = a_in.buttons & ~_restButtons; best < 0 && _step == kTrigger && pressed)
			for (int b = 0; b < 32 && best < 0; ++b)
				if (pressed & (1u << b))
					best = kFirstButton + b;

		if (best != _found) {
			_found = best;
			_hold = 0;
			_peak = best >= 0 && best < kFirstButton ? a_in.axes[best] : 1.0;
		} else if (best >= 0) {
			_hold += a_dt;
			if (best < kFirstButton && std::fabs(a_in.axes[best] - _rest[best]) > std::fabs(_peak - _rest[best]))
				_peak = a_in.axes[best];
		}

		if (_found >= 0 && _hold >= kHoldSeconds) {
			const int restarts = _restarts;
			Record();
			_idle = 0;
			if (_restarts == restarts) {
				_letGo = true;
				_timer = 0;
			}
		} else if (_step == kTrigger && _found < 0 && _timer > kSkipTrigger) {
			NextStep();
		} else if (_step == kThrottle && _found < 0 && _timer > kNothingMoves) {
			const double idle = _idle;  // nobody may be there at all
			const int restarts = _restarts;
			StartOver(kNotDown);
			_idle = idle;
			_restarts = restarts;
		}
		return _step == kFinished ? State::kDone : State::kRunning;
	}
}
