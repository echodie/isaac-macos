# lua 5.3.3, the game's Lua5.3.3r.dll, built as for windows: its local configuration is
# src/bridges/lua_config.h, and its c calls reach the game's functions through the bridge
FetchContent_Declare(lua
  URL https://www.lua.org/ftp/lua-5.3.3.tar.gz
  URL_HASH SHA256=5113c06884f7de453ce57702abaac1d618307f33f6789fa870e87a59d772aca2)
FetchContent_MakeAvailable(lua)

set(LUA_BUILD "${CMAKE_BINARY_DIR}/lua")

# ldo.c and luaconf.h, the two it changes, are rewritten only when they differ, so reconfiguring
# doesn't rebuild lua
file(COPY "${lua_SOURCE_DIR}/src/" DESTINATION "${LUA_BUILD}" FILES_MATCHING PATTERN "*.[ch]"
  PATTERN ldo.c EXCLUDE PATTERN luaconf.h EXCLUDE)
file(READ "${lua_SOURCE_DIR}/src/ldo.c" LUA_LDO)
string(REPLACE "n = (*f)(L);  /* do the actual call */" "n = luai_callC(L, f);" LUA_LDO_CALLS "${LUA_LDO}")
if(LUA_LDO_CALLS STREQUAL LUA_LDO)
  message(FATAL_ERROR "lua's ldo.c has no c call to route")
endif()
file(READ "${lua_SOURCE_DIR}/src/luaconf.h" LUA_CONF)
file(WRITE "${LUA_BUILD}/changed/ldo.c" "${LUA_LDO_CALLS}")
file(WRITE "${LUA_BUILD}/changed/luaconf.h" "${LUA_CONF}\n#include \"lua_config.h\"\n")
foreach(name ldo.c luaconf.h)
  file(COPY_FILE "${LUA_BUILD}/changed/${name}" "${LUA_BUILD}/${name}" ONLY_IF_DIFFERENT)
endforeach()

file(GLOB LUA_SOURCES "${LUA_BUILD}/l*.c")
list(REMOVE_ITEM LUA_SOURCES "${LUA_BUILD}/lua.c" "${LUA_BUILD}/luac.c")
add_library(lua OBJECT ${LUA_SOURCES})
target_include_directories(lua PUBLIC "${LUA_BUILD}" PRIVATE src/bridges)
target_compile_definitions(lua PUBLIC LUA_COMPAT_5_2 LUA_USE_C89)
target_compile_options(lua PRIVATE ${FLAGS} -O2 -g -Wno-deprecated-declarations -Wno-string-plus-int)
