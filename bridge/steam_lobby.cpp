#include "steam_lobby.h"
#include "steam_net.h"
#include "steam.h"
#include "main.h"

#include <public/steam/steam_api.h>
#include <public/steam/isteamnetworkingsockets.h>
#include <public/steam/isteamnetworkingutils.h>
#include <public/steam/steamnetworkingfakeip.h>

#include <chrono>
#include <map>
#include <sstream>
#include <string>
#include <vector>

// The lobby is a Steam-side record that says "this server exists": friends join
// through it, and a game can list it for everyone. The game itself runs over the
// FakeIP connection, so a player missing from the lobby is still in the game.
//
// g_currentLobby  the lobby of the server this process hosts
// g_joinedLobby   somebody else's, entered on the way to their server

#define LOBBY_KEY_GAME      "game"
#define LOBBY_KEY_CONNECT   "connect"
#define LOBBY_MAX_ROWS      50
#define LOBBY_MAX_KEYS      12
#define LOBBY_VALUE_MAX     96
#define LOBBY_SLOTS_DEFAULT 16
#define LOBBY_RETRY_MS      500
#define LOBBY_LEAVE_MS      20000   // a map change drops the connection for a few seconds

CSteamID g_currentLobby;
static CSteamID g_joinedLobby;

static bool        g_hosting;
static bool        g_connectSet;
static ELobbyType  g_type = k_ELobbyTypePublic;
static int         g_slots = LOBBY_SLOTS_DEFAULT;
static std::string g_game;
static std::map<std::string, std::string> g_data;
static uint64      g_nextRetry;
static uint64      g_lastClient;

static std::vector<CSteamID>    g_rows;
static std::vector<std::string> g_rowKeys;

static uint64 NowMs()
{
    using namespace std::chrono;
    return (uint64)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

static void SetCvar(const std::string& name, const std::string& value)
{
    if (g_ExecFromEngine) g_ExecFromEngine(("set " + name + " \"" + Steam_CleanText(value.c_str(), 512) + "\"\n").c_str());
}

static void PublishCurrentLobby()
{
    CSteamID lobby = g_currentLobby.IsValid() ? g_currentLobby : g_joinedLobby;
    SetCvar("steam_lobby", lobby.IsValid() ? std::to_string(lobby.ConvertToUint64()) : "");
}

static void ApplyLobbySettings()
{
    if (!g_currentLobby.IsValid() || !SteamMatchmaking()) return;
    SteamMatchmaking()->SetLobbyType(g_currentLobby, g_type);
    SteamMatchmaking()->SetLobbyMemberLimit(g_currentLobby, g_slots);
    if (!g_game.empty()) SteamMatchmaking()->SetLobbyData(g_currentLobby, LOBBY_KEY_GAME, g_game.c_str());
    for (const auto& kv : g_data)
        SteamMatchmaking()->SetLobbyData(g_currentLobby, kv.first.c_str(), kv.second.c_str());
}

void SteamNet_CreateLobby()
{
    if (!SteamMatchmaking() || g_hosting) return;
    g_hosting = true;
    g_connectSet = false;
    SteamMatchmaking()->CreateLobby(g_type, g_slots);
}

void SteamNet_DestroyLobby()
{
    g_hosting = false;
    g_connectSet = false;
    g_data.clear();
    if (g_currentLobby.IsValid() && SteamMatchmaking())
        SteamMatchmaking()->LeaveLobby(g_currentLobby);
    g_currentLobby.Clear();
    PublishCurrentLobby();
}

static void LeaveJoinedLobby()
{
    if (!g_joinedLobby.IsValid()) return;
    if (SteamMatchmaking()) SteamMatchmaking()->LeaveLobby(g_joinedLobby);
    g_joinedLobby.Clear();
    PublishCurrentLobby();
}

void SteamNet_InviteOverlay()
{
    if (!SteamFriends()) return;
    CSteamID lobby = g_currentLobby.IsValid() ? g_currentLobby : g_joinedLobby;
    if (!lobby.IsValid())
    {
        log("No valid lobby");
        return;
    }
    SteamFriends()->ActivateGameOverlayInviteDialog(lobby);
}

void SteamLobby_Frame()
{
    if (!SteamMatchmaking()) return;
    uint64 now = NowMs();

    // The FakeIP can arrive after the lobby does, and a lobby without it cannot be joined.
    if (g_currentLobby.IsValid() && !g_connectSet && now >= g_nextRetry)
    {
        g_nextRetry = now + LOBBY_RETRY_MS;
        const char* addr = SteamNet_ServerGetFakeIP_String();
        if (addr && addr[0])
            g_connectSet = SteamMatchmaking()->SetLobbyData(g_currentLobby, LOBBY_KEY_CONNECT, addr);
    }

    if (g_joinedLobby.IsValid())
    {
        if (SteamNet_IsClient()) g_lastClient = now;
        else if (now - g_lastClient > LOBBY_LEAVE_MS) LeaveJoinedLobby();
    }
}


class CLobbyCallback
{
public:
    CLobbyCallback() : m_LobbyCreated(this, &CLobbyCallback::OnLobbyCreated)
    {
    }
    STEAM_CALLBACK(CLobbyCallback, OnLobbyCreated, LobbyCreated_t, m_LobbyCreated);
};

void CLobbyCallback::OnLobbyCreated(LobbyCreated_t* p)
{
    if (p->m_eResult != k_EResultOK)
    {
        g_hosting = false;
        log("Steam: could not create a lobby (result " + std::to_string((int)p->m_eResult) + ")");
        return;
    }
    CSteamID lobby(p->m_ulSteamIDLobby);
    if (!g_hosting)     // the server stopped while Steam was still answering
    {
        SteamMatchmaking()->LeaveLobby(lobby);
        return;
    }
    g_currentLobby = lobby;
    g_nextRetry = 0;
    ApplyLobbySettings();
    PublishCurrentLobby();
}

static CLobbyCallback g_LobbyCallback;


// ----- browsing -----

class CLobbySearch
{
public:
    void Start(int maxRows)
    {
        SteamMatchmaking()->AddRequestLobbyListStringFilter(LOBBY_KEY_GAME, g_game.c_str(), k_ELobbyComparisonEqual);
        SteamMatchmaking()->AddRequestLobbyListDistanceFilter(k_ELobbyDistanceFilterWorldwide);
        SteamMatchmaking()->AddRequestLobbyListResultCountFilter(maxRows);
        m_result.Set(SteamMatchmaking()->RequestLobbyList(), this, &CLobbySearch::OnList);
    }

private:
    void OnList(LobbyMatchList_t* p, bool failed);
    CCallResult<CLobbySearch, LobbyMatchList_t> m_result;
};

// One cvar per lobby: "members|slots|<value of each requested key>|...".
void CLobbySearch::OnList(LobbyMatchList_t* p, bool failed)
{
    g_rows.clear();
    if (failed)
    {
        SetCvar("steam_lobby_count", "0");
        SetCvar("steam_lobby_search", "failed");
        return;
    }
    for (uint32 i = 0; i < p->m_nLobbiesMatching && g_rows.size() < LOBBY_MAX_ROWS; ++i)
    {
        CSteamID lobby = SteamMatchmaking()->GetLobbyByIndex((int)i);
        if (!lobby.IsValid() || lobby == g_currentLobby) continue;
        if (Steam_CleanAddress(SteamMatchmaking()->GetLobbyData(lobby, LOBBY_KEY_CONNECT)).empty()) continue;

        std::string row = std::to_string(SteamMatchmaking()->GetNumLobbyMembers(lobby)) + "|" + std::to_string(SteamMatchmaking()->GetLobbyMemberLimit(lobby));
        for (const std::string& key : g_rowKeys)
        {
            std::string value = Steam_CleanText(SteamMatchmaking()->GetLobbyData(lobby, key.c_str()), LOBBY_VALUE_MAX);
            for (char& c : value) if (c == '|') c = '/';
            row += "|" + value;
        }
        SetCvar("steam_lobby_" + std::to_string(g_rows.size()), row);
        g_rows.push_back(lobby);
    }
    SetCvar("steam_lobby_count", std::to_string(g_rows.size()));
    SetCvar("steam_lobby_search", "done");
}

static CLobbySearch g_search;


// ----- commands from the game -----

static bool ValidKey(const std::string& key)
{
    if (key.empty() || key.size() > 32) return false;
    for (char c : key)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
    return true;
}

static bool ParseType(const std::string& s, ELobbyType& out)
{
    if (s == "public")       out = k_ELobbyTypePublic;
    else if (s == "friends") out = k_ELobbyTypeFriendsOnly;
    else if (s == "private") out = k_ELobbyTypePrivate;
    else return false;
    return true;
}

// "lobby <verb> ...", see docs/API.md. Settings may arrive before the lobby exists;
// they are kept and applied when it is created.
bool SteamLobby_Command(const std::string& line)
{
    std::istringstream in(line);
    std::string verb, arg;
    in >> verb >> arg;

    if (verb == "game")
    {
        if (!ValidKey(arg)) return false;
        g_game = arg;
        ApplyLobbySettings();
        return true;
    }
    if (verb == "type")
    {
        if (!ParseType(arg, g_type)) return false;
        ApplyLobbySettings();
        return true;
    }
    if (verb == "max")
    {
        int n = atoi(arg.c_str());
        if (n < 1 || n > 250) return false;     // Steam's own ceiling
        g_slots = n;
        ApplyLobbySettings();
        return true;
    }
    if (verb == "set")
    {
        if (!ValidKey(arg) || arg == LOBBY_KEY_CONNECT || arg == LOBBY_KEY_GAME) return false;
        if (g_data.size() >= 32 && !g_data.count(arg)) return false;
        std::string value;
        std::getline(in >> std::ws, value);
        value = Steam_CleanText(value.c_str(), LOBBY_VALUE_MAX);
        g_data[arg] = value;
        if (g_currentLobby.IsValid() && SteamMatchmaking())
            SteamMatchmaking()->SetLobbyData(g_currentLobby, arg.c_str(), value.c_str());
        return true;
    }

    if (!g_steamInitialized || !SteamMatchmaking()) return false;

    if (verb == "list")
    {
        if (g_game.empty()) return false;       // app 480 is shared by every test game
        g_rowKeys.clear();
        while (!arg.empty() && g_rowKeys.size() < LOBBY_MAX_KEYS)
        {
            if (!ValidKey(arg)) return false;
            g_rowKeys.push_back(arg);
            arg.clear();
            in >> arg;
        }
        SetCvar("steam_lobby_search", "busy");
        g_search.Start(LOBBY_MAX_ROWS);
        return true;
    }
    if (verb == "join")
    {
        if (arg.empty() || arg.find_first_not_of("0123456789") != std::string::npos) return false;
        size_t i = (size_t)strtoul(arg.c_str(), nullptr, 10);
        if (i >= g_rows.size()) return false;
        LeaveJoinedLobby();
        SteamMatchmaking()->JoinLobby(g_rows[i]);
        return true;
    }
    if (verb == "leave")
    {
        LeaveJoinedLobby();
        return true;
    }
    if (verb == "invite")
    {
        SteamNet_InviteOverlay();
        return g_currentLobby.IsValid() || g_joinedLobby.IsValid();
    }
    return false;
}


class CJoinRequestHandler
{
public:
    CJoinRequestHandler()
        : m_OnGameLobbyJoinRequested(this, &CJoinRequestHandler::OnGameLobbyJoinRequested)
        , m_OnLobbyEnter(this, &CJoinRequestHandler::OnLobbyEnter)
    {
    }
    STEAM_CALLBACK(CJoinRequestHandler, OnGameLobbyJoinRequested, GameLobbyJoinRequested_t, m_OnGameLobbyJoinRequested);
    STEAM_CALLBACK(CJoinRequestHandler, OnLobbyEnter, LobbyEnter_t, m_OnLobbyEnter);
};

// Entering the lobby first keeps its member count honest; OnLobbyEnter connects.
void CJoinRequestHandler::OnGameLobbyJoinRequested(GameLobbyJoinRequested_t* p)
{
    LeaveJoinedLobby();
    SteamMatchmaking()->JoinLobby(p->m_steamIDLobby);
}

void CJoinRequestHandler::OnLobbyEnter(LobbyEnter_t* p)
{
    CSteamID lobby(p->m_ulSteamIDLobby);
    if (p->m_EChatRoomEnterResponse != k_EChatRoomEnterResponseSuccess)
    {
        log("Steam: could not enter the lobby (response " + std::to_string(p->m_EChatRoomEnterResponse) + ")");
        SetCvar("steam_lobby_search", "joinfailed");
        return;
    }
    if (lobby == g_currentLobby || SteamMatchmaking()->GetLobbyOwner(lobby) == SteamUser()->GetSteamID())
        return;

    g_joinedLobby = lobby;
    g_lastClient = NowMs();
    PublishCurrentLobby();
    if (!Steam_Connect(SteamMatchmaking()->GetLobbyData(lobby, LOBBY_KEY_CONNECT)))
    {
        log("Steam: that lobby has no server address");
        SetCvar("steam_lobby_search", "joinfailed");
        LeaveJoinedLobby();
    }
}

static CJoinRequestHandler g_JoinRequest;


//Not a lobby, direct invite

class CSteamInviteHandler
{
public:
    CSteamInviteHandler() : m_GameJoinRequested(this, &CSteamInviteHandler::OnGameRichPresenceJoinRequested)
    {
    }

private:
    STEAM_CALLBACK(CSteamInviteHandler, OnGameRichPresenceJoinRequested, GameRichPresenceJoinRequested_t, m_GameJoinRequested);
};

static CSteamInviteHandler g_SteamInviteHandler;

void CSteamInviteHandler::OnGameRichPresenceJoinRequested(GameRichPresenceJoinRequested_t* pParam)
{
    // Rich presence carries "+connect a.b.c.d:port", an invite the bare address.
    if (!Steam_Connect(pParam->m_rgchConnect))
        log("Steam: that invite has no server address");
}




void SteamNet_InviteFriendToCurrentServer(const char* str)
{
    if (!str || !*str)
    {
        log("steam_invite: empty SteamID string");
        return;
    }

    if (!SteamAPI_IsSteamRunning() || !SteamUser() || !SteamFriends())
    {
        log("steam_invite: Steam API not available");
        return;
    }

    // Parse SteamID64
    char* end = NULL;
    uint64 id64 = strtoull(str, &end, 10);
    if (!end || *end != '\0' || id64 == 0)
    {
        log("steam_invite: (" + std::string(str) + ") is not a valid steamid64");
        return;
    }

    CSteamID steamid(id64);
    if (!steamid.IsValid())
    {
        log("steam_invite: invalid SteamID64 " + std::string(str));
        return;
    }

    const char* addr = SteamNet_ServerGetFakeIP_String();
    if (!addr || !addr[0])
    {
        log("steam_invite: steam_fakeip is empty");
        return;
    }
    // Send invite
    bool ok = SteamFriends()->InviteUserToGame(steamid, addr);
}