#pragma once
// When a switch on the radio counts.
// Pure C++ with no game dependencies so it can be unit-tested on any platform.

namespace sf
{
	// A switch left on from the last flight must not set anything off, so it only counts once it has been
	// seen off. Only real data from the radio is considered: a radio that hasn't sent anything yet reads as
	// centered, which looks like "off" whatever the switch is really set to.
	class TriggerGate
	{
	public:
		void Reset() { *this = {}; }

		// True while the switch is on and counts.
		bool Update(bool a_realData, bool a_on, double a_dt)
		{
			constexpr double kOffFor = 0.05;  // s; longer than a glitch, shorter than anyone can flip it
			if (!a_realData)
				return false;
			if (!_ready) {
				_off = a_on ? 0.0 : _off + a_dt;
				_ready = _off >= kOffFor;
			}
			return _ready && a_on;
		}

		bool Ready() const { return _ready; }

	private:
		bool _ready{ false };
		double _off{ 0 };
	};
}
