#pragma once

#include <string>
#include <public/steam/steam_api.h>
extern CSteamID g_currentLobby;
void SteamNet_CreateLobby();
void SteamNet_DestroyLobby();
void SteamNet_InviteOverlay();
void SteamLobby_Frame();
bool SteamLobby_Command(const std::string& line);
