#include "FlightModel.h"

#include <algorithm>

namespace sf
{
	namespace
	{
		constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
	}

	double BetaflightRate(double stick, const Rates& r)
	{
		stick = std::clamp(stick, -1.0, 1.0);
		const double absStick = std::fabs(stick);

		double cmd = stick;
		if (r.expo > 0.0) {
			const double e = std::clamp(r.expo, 0.0, 1.0);
			cmd = stick * absStick * absStick * absStick * e + stick * (1.0 - e);
		}

		double rcRate = r.rcRate;
		if (rcRate > 2.0)
			rcRate += 14.54 * (rcRate - 2.0);

		double angleRate = 200.0 * rcRate * cmd;
		if (r.superRate > 0.0) {
			const double factor = 1.0 / std::clamp(1.0 - absStick * r.superRate, 0.01, 1.0);
			angleRate *= factor;
		}
		return std::clamp(angleRate, -1998.0, 1998.0);  // Betaflight's hard limit
	}

	double ApplyThrottleCurve(double t, double mid, double expo)
	{
		t = std::clamp(t, 0.0, 1.0);
		if (expo <= 0.0)
			return t;
		// Betaflight thr_mid/thr_expo curve
		const double tmp = t - mid;
		const double y = tmp > 0 ? (1.0 - mid) : (tmp < 0 ? mid : 1.0);
		const double n = y != 0 ? tmp / y : 0.0;
		return std::clamp(mid + tmp * (1.0 - expo + expo * n * n), 0.0, 1.0);
	}

	void FlightModel::Reset(const Vec3& posM, double yawRadRH)
	{
		state = {};
		state.pos = posM;
		state.q = Quat::AxisAngle({ 0, 0, 1 }, yawRadRH);
		armed = false;
	}

	Quat LookAlong(const Vec3& direction)
	{
		const double length = direction.Length();
		if (length <= 0.0)
			return {};
		const double heading = std::atan2(direction.x, direction.y);  // clockwise from north
		const double elevation = std::asin(std::clamp(direction.z / length, -1.0, 1.0));
		return Quat::AxisAngle({ 0, 0, 1 }, -heading) * Quat::AxisAngle({ 1, 0, 0 }, elevation);
	}

	Quat FlightModel::CameraOrientation() const
	{
		const Quat tilt = Quat::AxisAngle({ 1, 0, 0 }, params.cameraUptiltDeg * kDegToRad);
		return state.q * tilt;
	}

	void FlightModel::Step(const Sticks& in, double dt)
	{
		// Equal sub-steps that add up to exactly dt. Fixed ones with a remainder carried over would make the
		// distance covered per frame jump by up to 12%, which shows as judder.
		dt = std::clamp(dt, 0.0, kLongestFrame);
		const int steps = static_cast<int>(std::ceil(dt / kSubStep));
		for (int i = 0; i < steps; ++i)
			Integrate(in, dt / steps);
	}

	void FlightModel::Integrate(const Sticks& in, double h)
	{
		const auto& p = params;

		// 1. Rate setpoints (body frame). See header for sign conventions.
		Vec3 target{};
		if (armed) {
			target.x = -BetaflightRate(in.pitch, p.pitch) * kDegToRad;  // stick forward -> nose down
			target.y = BetaflightRate(in.roll, p.roll) * kDegToRad;     // stick right -> right side down
			target.z = -BetaflightRate(in.yaw, p.yaw) * kDegToRad;      // stick right -> clockwise from above
		}

		// 2. Idealised rate controller: first-order lag towards setpoint.
		const double a = 1.0 - std::exp(-h / p.rateTau);
		state.omega += (target - state.omega) * a;

		// 3. Integrate orientation: q' = 0.5 * q * (0, omega)
		const Quat w{ 0, state.omega.x, state.omega.y, state.omega.z };
		const Quat dq = state.q * w;
		state.q.w += 0.5 * dq.w * h;
		state.q.x += 0.5 * dq.x * h;
		state.q.y += 0.5 * dq.y * h;
		state.q.z += 0.5 * dq.z * h;
		state.q.Normalize();

		// 4. Motors
		double cmd = 0.0;
		if (armed)
			cmd = std::max(p.idleThrottle, ApplyThrottleCurve(in.throttle, p.throttleMid, p.throttleExpo));
		const double m = 1.0 - std::exp(-h / p.motorTau);
		state.thrustCmd += (cmd - state.thrustCmd) * m;

		// 5. Forces (world frame)
		const Vec3 thrust = state.q.Rotate({ 0, 0, state.thrustCmd * p.maxThrustN });
		const Vec3 vb = state.q.InverseRotate(state.vel);
		const Vec3 dragBody{
			-(p.dragQuad.x * vb.x * std::fabs(vb.x) + p.dragLinear * vb.x),
			-(p.dragQuad.y * vb.y * std::fabs(vb.y) + p.dragLinear * vb.y),
			-(p.dragQuad.z * vb.z * std::fabs(vb.z) + p.dragLinear * vb.z)
		};
		const Vec3 drag = state.q.Rotate(dragBody);
		const Vec3 gravity{ 0, 0, -p.gravity * p.massKg };

		const Vec3 accel = (thrust + drag + gravity) * (1.0 / p.massKg);

		// 6. Semi-implicit Euler
		state.vel += accel * h;
		state.pos += state.vel * h;
	}
}
