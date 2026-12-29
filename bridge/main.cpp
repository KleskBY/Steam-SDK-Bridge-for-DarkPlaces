#include "main.h"
#include "achievement.h"
#include "workshop.h"


#if defined(_MSC_VER) && !defined(_WIN64)
	#pragma comment(lib, "steam_api.lib")
#elif defined(_MSC_VER)
	#pragma comment(lib, "steam_api64.lib")
#endif

