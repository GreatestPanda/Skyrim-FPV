#pragma once
// The camera during a flight, and the view the player gets back afterwards.
// Everything here belongs on the game's own thread.

#include "FlightModel.h"

#include <RE/Skyrim.h>

namespace sf::view
{
	struct Pose
	{
		RE::NiPoint3 at{};
		Quat look{};
	};

	bool InFreeCamera();
	bool Riding();  // a horse or a dragon

	// Takes the camera for a flight. False if the game won't let go of it.
	bool Take();
	// Every frame of a flight: takes the camera back if something else has grabbed it (a kill camera, a script).
	void Hold();
	void SetPose(const Pose& a_pose);
	// What they were looking at when the flight began.
	const Pose& Home();
	// Back to the view they had, with the right body showing.
	void GiveBack();
	// The view they had is through their own eyes.
	bool FirstPerson();
	// For when a save loads or the game moves the player mid-flight: lets go now and brings the normal view
	// back as soon as they have a body again.
	void Drop();
	// Every frame outside a flight. a_unseen: they have the view back, but their body isn't there yet.
	void Idle(double a_dt, bool a_unseen);
	// A different game is loading: it brings its own bodies.
	void Forget();

	// For the camera hooks.
	bool Active();  // a flight has the camera
	void WriteTo(RE::FreeCameraState* a_state);  // the drone's view; also keeps both of the player's bodies hidden
	void Lean(RE::TESCamera* a_camera);
	RE::NiQuaternion Rotation();
	RE::NiPoint3 Position();
}
