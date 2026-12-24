#pragma once

// Is the local player somewhere he may not be? Hooks the function that reports changes of that to the game.

namespace trespass {

bool Install(); // does nothing if already installed
void Remove();
void Reset();   // new level
bool Active();

} // namespace trespass
