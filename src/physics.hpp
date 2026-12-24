#pragma once

// The player's jump at VR frame rates.
//
// character_physics (CharacterPhysics.cpp) ends a jump as soon as the body is
// within m_GroundTolerance (5 cm) of the ground after a frame. At 30-60 fps the
// first frame of a jump lifts the body well past that; with alternate-eye
// stereo the game runs so fast that the first frame lifts it only 1-2 cm, so
// the game decides it has landed and the jump dies (the grunt still plays).
//
// The player's character_physics is found in memory (its constructor defaults
// are a recognisable run of floats: ground tolerance, 50, 980, gravity) and,
// only while the body is in the air and still rising, its ground tolerance is
// set below zero. At the top of the jump the game's value is put back, so landing
// works as before. The game's real jump then happens: you can jump onto things.
namespace vr::physics {

// Once per frame on the game's thread (in Present). gameplay: in game, not in a menu.
void Update(bool gameplay);
void LogStats();
// The player's feet (character_physics position, world cm), when the record is known.
bool GetPlayerFeet(float position[3]);

} // namespace vr::physics
