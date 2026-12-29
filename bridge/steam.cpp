#include "steam.h"

#include <public/steam/steam_api.h>
#include "main.h"
#include "steam_lobby.h"
#include "steam_net.h"

bool g_steamInitialized = false;

void (*g_ExecFromEngine)(const char* cmd) = nullptr;

bool Steam_Init()
{
	if (!SteamAPI_Init())
	{
		log("SteamAPI_Init error");
		return false;
	}

	if (!SteamUser()->BLoggedOn())
	{
		log("Steam: Steam user is not logged in");
		return false;
	}

	log("Steam: successfully initialized");

	g_steamInitialized = true;
	return true;
}

void Steam_Frame()
{
	if (!g_steamInitialized) return;
	SteamAPI_RunCallbacks();
	SteamLobby_Frame();
}

void Steam_Shutdown()
{
	if (!g_steamInitialized) return;
	SteamNet_Shutdown();	// every interface pointer is dead after the next line
	SteamAPI_Shutdown();
	g_steamInitialized = false;
}

char* Steam_GetSteamIDStr()
{
	static char buffer[32] = "";  // static so it stays alive
	buffer[0] = '\0';

	if (!g_steamInitialized || !SteamUser())
		return buffer;

	uint64 id64 = SteamUser()->GetSteamID().ConvertToUint64();
	snprintf(buffer, sizeof(buffer), "%llu", (unsigned long long)id64);
	return buffer;
}

// Lobby data, rich presence and close reasons are written by other people and end up
// in the engine's console. Everything the console gives a meaning to is dropped.
std::string Steam_CleanText(const char* text, size_t maxLength)
{
	std::string out;
	for (; text && *text && out.size() < maxLength; ++text)
	{
		unsigned char c = (unsigned char)*text;
		if (c < 32 || c == 127) c = ' ';
		if (c == '"' || c == '\\' || c == ';' || c == '$') continue;
		out += (char)c;
	}
	if (text && ((unsigned char)*text & 0xC0) == 0x80)	// the cut fell inside a UTF-8 character
	{
		while (!out.empty() && ((unsigned char)out.back() & 0xC0) == 0x80) out.pop_back();
		if (!out.empty()) out.pop_back();
	}
	return out;
}

// "a.b.c.d:port", with or without a leading "+connect ", or "" for anything else.
std::string Steam_CleanAddress(const char* text)
{
	if (!text) return "";
	while (*text == ' ' || *text == '+') ++text;
	if (!strncmp(text, "connect ", 8)) text += 8;

	unsigned a, b, c, d, port;
	int used = 0;
	if (sscanf(text, "%3u.%3u.%3u.%3u:%5u%n", &a, &b, &c, &d, &port, &used) != 5) return "";
	if (text[used] || a > 255 || b > 255 || c > 255 || d > 255 || !port || port > 65535) return "";

	char buffer[32];
	snprintf(buffer, sizeof(buffer), "%u.%u.%u.%u:%u", a, b, c, d, port);
	return buffer;
}

bool Steam_Connect(const char* text)
{
	std::string addr = Steam_CleanAddress(text);
	if (!g_ExecFromEngine || addr.empty()) return false;
	g_ExecFromEngine(("connect " + addr + "\n").c_str());
	return true;
}

int Steam_Command(const char* line)
{
	std::string s = line ? line : "";
	if (s == "version") return STEAMBRIDGE_VERSION;
	if (s == "persona")		// the player's Steam name, so a game can stop calling everyone "player"
	{
		if (!g_steamInitialized || !SteamFriends() || !g_ExecFromEngine) return 0;
		g_ExecFromEngine(("set steam_persona \"" + Steam_CleanText(SteamFriends()->GetPersonaName(), 64) + "\"\n").c_str());
		return 1;
	}
	if (!s.compare(0, 6, "lobby ")) return SteamLobby_Command(s.substr(6)) ? 1 : 0;
	return 0;
}

void Steam_OpenUrl(const char* url)
{
	if (!url || !url[0] || !g_steamInitialized || !SteamFriends())
		return;
	SteamFriends()->ActivateGameOverlayToWebPage(url, k_EActivateGameOverlayToWebPageMode_Default);
}