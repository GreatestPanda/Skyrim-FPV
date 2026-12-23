#pragma once
// Skyrim FPV - acro quadcopter flight model.
// Pure C++ with no game dependencies so it can be unit-tested on any platform.
//
// Frames: right-handed, Z up, matching Skyrim world axes (X east, Y north, Z up).
// Body frame: +X = right, +Y = forward (nose), +Z = up (thrust axis).
// All internal units are SI (meters, seconds, kilograms, radians).

#include <cmath>

namespace sf
{
	struct Vec3
	{
		double x{ 0 }, y{ 0 }, z{ 0 };
		Vec3 operator+(const Vec3& o) const { return { x + o.x, y + o.y, z + o.z }; }
		Vec3 operator-(const Vec3& o) const { return { x - o.x, y - o.y, z - o.z }; }
		Vec3 operator*(double s) const { return { x * s, y * s, z * s }; }
		Vec3& operator+=(const Vec3& o) { x += o.x; y += o.y; z += o.z; return *this; }
		double Dot(const Vec3& o) const { return x * o.x + y * o.y + z * o.z; }
		double Length() const { return std::sqrt(Dot(*this)); }
	};

	struct Quat  // unit quaternion, body -> world
	{
		double w{ 1 }, x{ 0 }, y{ 0 }, z{ 0 };

		static Quat AxisAngle(const Vec3& axis, double angle)
		{
			const double h = angle * 0.5, s = std::sin(h);
			return { std::cos(h), axis.x * s, axis.y * s, axis.z * s };
		}
		Quat operator*(const Quat& b) const
		{
			return { w * b.w - x * b.x - y * b.y - z * b.z,
				w * b.x + x * b.w + y * b.z - z * b.y,
				w * b.y - x * b.z + y * b.w + z * b.x,
				w * b.z + x * b.y - y * b.x + z * b.w };
		}
		Quat Conjugate() const { return { w, -x, -y, -z }; }
		void Normalize()
		{
			const double n = std::sqrt(w * w + x * x + y * y + z * z);
			w /= n; x /= n; y /= n; z /= n;
		}
		Vec3 Rotate(const Vec3& v) const  // body -> world
		{
			const Quat p{ 0, v.x, v.y, v.z };
			const Quat r = (*this) * p * Conjugate();
			return { r.x, r.y, r.z };
		}
		Vec3 InverseRotate(const Vec3& v) const  // world -> body
		{
			return Conjugate().Rotate(v);
		}
	};

	// Betaflight-style rates (same numbers you'd type into Betaflight or Uncrashed's rates screen).
	struct Rates
	{
		double rcRate{ 1.0 };
		double superRate{ 0.70 };
		double expo{ 0.0 };
	};

	struct FlightParams
	{
		Rates roll{}, pitch{}, yaw{};

		double massKg{ 0.65 };          // 5" freestyle quad, battery included
		double maxThrustN{ 45.0 };      // ~7:1 thrust-to-weight
		double motorTau{ 0.025 };       // motor spool-up time constant (s)
		double rateTau{ 0.020 };        // how fast the "PID loop" reaches the rate setpoint (s)
		double gravity{ 9.81 };

		// Quadratic drag per body axis: F = -k * v * |v|   (N per (m/s)^2)
		Vec3 dragQuad{ 0.030, 0.022, 0.080 };
		double dragLinear{ 0.02 };      // small linear term so it settles at low speed

		double throttleMid{ 0.5 };      // Betaflight thr_mid
		double throttleExpo{ 0.0 };     // Betaflight thr_expo
		double idleThrottle{ 0.04 };    // air-mode idle when armed

		double cameraUptiltDeg{ 25.0 };
	};

	// Stick inputs, already normalised. roll/pitch/yaw in [-1,1], throttle in [0,1].
	// pitch: +1 = stick forward (nose down). roll: +1 = right. yaw: +1 = right.
	struct Sticks
	{
		double roll{ 0 }, pitch{ 0 }, yaw{ 0 }, throttle{ 0 };
	};

	struct DroneState
	{
		Vec3 pos{};        // m, world
		Vec3 vel{};        // m/s, world
		Quat q{};          // body -> world
		Vec3 omega{};      // rad/s, body frame (x: pitch axis, y: roll axis, z: yaw axis)
		double thrustCmd{ 0 };  // 0..1 after motor lag
	};

	// Betaflight "classic" rates: returns deg/s for a stick deflection in [-1,1].
	double BetaflightRate(double stick, const Rates& r);
	double ApplyThrottleCurve(double t, double mid, double expo);

	// Looking along a direction with the horizon level.
	Quat LookAlong(const Vec3& direction);

	class FlightModel
	{
	public:
		FlightParams params{};
		DroneState state{};
		bool armed{ false };

		void Reset(const Vec3& posM, double yawRadRH);
		// Advances the simulation by exactly dt seconds (at most kLongestFrame), in sub-steps of at most kSubStep.
		void Step(const Sticks& in, double dt);
		// Orientation of the FPV camera (body orientation pitched up by the camera uptilt).
		Quat CameraOrientation() const;

		static constexpr double kSubStep = 1.0 / 500.0;
		static constexpr double kLongestFrame = 0.25;  // anything longer is a pause, not a slow frame

	private:
		void Integrate(const Sticks& in, double h);
	};
}
