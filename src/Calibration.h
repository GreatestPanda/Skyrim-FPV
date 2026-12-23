#pragma once
// The radio calibration wizard: works out which stick and switch is which by asking for one at a time.
// Pure C++ with no game or Windows dependencies so it can be unit-tested on any platform.

#include "Config.h"
#include "Input.h"

#include <cstdint>
#include <string>

namespace sf
{
	class Calibration
	{
	public:
		struct Result
		{
			AxisMap roll{}, pitch{}, yaw{}, throttle{};
			SwitchSource trigger{};
		};
		enum class State { kRunning, kDone, kGivenUp };

		void Start() { *this = {}; }
		// Call once a frame with real data from the radio.
		State Update(const input::RawState& a_in, double a_dt);

		std::string Prompt() const;
		float Progress() const;  // 0..1, for the bar under the prompt
		const Result& GetResult() const { return _result; }

	private:
		enum Step { kRest, kThrottle, kYaw, kPitch, kRoll, kTrigger, kFinished };

		void NextStep();
		void StartOver(const char* a_why);
		void Record();

		static constexpr int kFirstButton = 100;  // _found holds an axis, or this plus a button

		Step _step{ kRest };
		bool _letGo{ false };   // recorded; waiting for the stick or switch to come back
		double _timer{ 0 };     // time in this step
		double _hold{ 0 };      // time the current candidate has been held
		double _idle{ 0 };      // time since anything was recorded
		int _found{ -1 };
		double _peak{ 0 };      // furthest reading of the candidate while held
		double _sum[input::kNumAxes]{};
		int _samples{ 0 };
		double _rest[input::kNumAxes]{};
		std::uint32_t _restButtons{ 0 };
		bool _used[input::kNumAxes]{};
		int _restarts{ 0 };
		std::string _why{ "Radio calibration. " };  // or why it started over; shown with the first prompt
		Result _result{};
	};
}
