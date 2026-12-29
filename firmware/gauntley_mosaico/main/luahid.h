#pragma once
#include "lua.h"
void luahid_open(lua_State *l);
void luanet_open(lua_State *l);
void luahid_release(void);                    // lets go of every key and button
void script_pause(lua_State *l, int ms);      // waits; raises an error if the script was stopped
void script_nap(int ms);                      // waits without raising
bool script_ending(void);
