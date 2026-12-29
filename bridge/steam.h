#pragma once

#include <string>

#define STEAMBRIDGE_VERSION 2	// 2: SB_Command and the lobby browser

extern bool g_steamInitialized;
extern void (*g_ExecFromEngine)(const char* cmd);

bool Steam_Init();
void Steam_Frame();
void Steam_Shutdown();
char* Steam_GetSteamIDStr();
bool Steam_Connect(const char* text);
int Steam_Command(const char* line);
std::string Steam_CleanText(const char* text, size_t maxLength);
std::string Steam_CleanAddress(const char* text);
void Steam_OpenUrl(const char* url);