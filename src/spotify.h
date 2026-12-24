#pragma once
void spotifyTick();         // call often from the network task; does nothing until due
void spotifyReset();        // credentials changed: try them now
bool spotifyConfigured();
