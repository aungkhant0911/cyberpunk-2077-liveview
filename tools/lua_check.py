import ctypes, sys
if len(sys.argv) < 2:
    sys.exit("usage: lua_check.py <lua-file> [path-to-lua53-64.dll]")
# Default: Cheat Engine's Lua 5.3 DLL (override with a second argument).
dll_path = sys.argv[2] if len(sys.argv) > 2 else r"C:\Program Files\Cheat Engine 7.5\lua53-64.dll"
lua = ctypes.CDLL(dll_path)
lua.luaL_newstate.restype = ctypes.c_void_p
L = lua.luaL_newstate()
src = open(sys.argv[1], "rb").read()
name = (b"@" + sys.argv[1].encode())
lua.luaL_loadbufferx.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_char_p, ctypes.c_char_p]
lua.luaL_loadbufferx.restype = ctypes.c_int
r = lua.luaL_loadbufferx(ctypes.c_void_p(L), src, len(src), name, None)
print("load result:", r)
if r != 0:
    lua.lua_tolstring.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p]
    lua.lua_tolstring.restype = ctypes.c_char_p
    print(lua.lua_tolstring(ctypes.c_void_p(L), -1, None).decode("utf-8", "replace"))
    sys.exit(1)
print("lua syntax OK")
