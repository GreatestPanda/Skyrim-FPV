#pragma once
// Frame times for the flight model.
// Pure C++ with no game dependencies so it can be unit-tested on any platform.

#include <cmath>

namespace sf
{
	// The time measured between two frames wobbles by a millisecond or two around the real rhythm of the
	// screen. At 100 km/h a millisecond is 3 cm, enough to see as judder. This locks on to the rhythm (a
	// critically damped loop, about a third of a second) without ever losing time: what it holds back it
	// hands over during the next frames. Slow frames pass straight through.
	class FrameClock
	{
	public:
		void Reset() { *this = {}; }

		double Next(double a_measured)
		{
			constexpr double kSlowFrame = 0.45;  // further than this from the rhythm isn't wobble
			constexpr int kNewRate = 3;          // this many in a row is a new frame rate
			constexpr double kCatchUp = 0.1, kFollow = 0.0025;
			if (_period <= 0.0) {
				_period = a_measured;
				return a_measured;
			}
			if (std::fabs(a_measured - _period) > kSlowFrame * _period) {
				if (++_slow >= kNewRate) {
					_period = a_measured;
					_slow = 0;
				}
				return a_measured;
			}
			_slow = 0;
			_held += a_measured - _period;
			const double out = _period + kCatchUp * _held;
			_period += kFollow * _held;
			_held *= 1.0 - kCatchUp;
			return out;
		}

		double Held() const { return _held; }

	private:
		double _period{ 0 };
		double _held{ 0 };
		int _slow{ 0 };
	};
}
