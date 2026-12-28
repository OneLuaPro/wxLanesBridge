/*
Copyright (c) 2026 Kritzel Kratzel for OneLuaPro.
SPDX-License-Identifier: MIT

Events from the threads of Lua Lanes to the windows of wxLua. README.md describes
the functions.
*/

#ifndef WXLANESBRIDGE_VERSION
#error "WXLANESBRIDGE_VERSION is set by CMakeLists.txt."
#endif

#include <atomic>
#include <climits>
#include <cstring>
#include <string>
#include <unordered_set>
#include <lua.hpp>
// Only headers of the wxWidgets library "base". <wx/wx.h> refers to the GUI
// libraries, too, which this module is not linked to.
#include <wx/event.h>
#include <wx/string.h>
#include <wx/thread.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

// WXLANESBRIDGE_VERSION is a number without quotes, for example 1.1.0
#define STRING(x) STRING_(x)
#define STRING_(x) #x

// A Lua error leaves a function with longjmp(). On Windows this runs the C++
// destructors on the way, but the compiler assumes that C functions such as
// luaL_error() never do that (/EHsc). In a function with C++ objects it may
// therefore destroy objects which do not exist yet. So C++ objects and calls of
// the Lua API live in separate functions here, and the compiler must not join
// them again.
#ifdef _MSC_VER
#define NOINLINE __declspec(noinline)
#else
#define NOINLINE __attribute__((noinline))
#endif

// All variables are shared by the whole process, that is by all lanes.
static std::atomic<wxEventType> s_defaultEventID(wxID_ANY);

// The objects which may receive events: getPointer() adds them, their
// destruction removes them. postEvent() holds the lock while it posts, so the
// object cannot disappear in the meantime. Both variables are never destroyed,
// because wxWidgets deletes its last objects after the end of the static
// variables of this file.
static wxCriticalSection& s_lock = *new wxCriticalSection;
static std::unordered_set<void*>& s_targets = *new std::unordered_set<void*>;

// Tells the bridge that an object goes away. wxWidgets deletes the user data of
// event handlers at the beginning of ~wxEvtHandler(), before it throws away the
// pending events. Later would be too late: an event which arrives after that
// step leaves a dangling pointer in the list of the application.
class TargetGuard : public wxObject {
public:
  explicit TargetGuard(void* target) : m_target(target) {}
  virtual ~TargetGuard() {
    wxCriticalSectionLocker locker(s_lock);
    s_targets.erase(m_target);
  }
private:
  void* m_target;
};

// Never called, there are no events of the type wxEVT_NULL.
static void ignoreEvent(wxEvent&) {}

// Adds an object to the targets. No calls of the Lua API in here!
static NOINLINE void addTarget(void* target) {
  bool isNew;
  {
    wxCriticalSectionLocker locker(s_lock);
    isNew = s_targets.insert(target).second;
  }
  if (isNew) {
    static_cast<wxEvtHandler*>(target)->Bind(wxEventTypeTag<wxEvent>(wxEVT_NULL),
      &ignoreEvent, wxID_ANY, wxID_ANY, new TargetGuard(target));
  }
}

// Keeps this library in memory until the process ends. Lua unloads it before
// wxLua, but wxLua may still hold events and guards, whose code is in here.
static void pinLibrary() {
#ifdef _WIN32
  HMODULE module;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                     GET_MODULE_HANDLE_EX_FLAG_PIN,
                     reinterpret_cast<LPCWSTR>(&pinLibrary), &module);
#else
  Dl_info info;
  if (dladdr(reinterpret_cast<void*>(&pinLibrary), &info)) {
    dlopen(info.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE);
  }
#endif
}

// init(id): stores the number of wxEVT_THREAD in wxLua. wxWidgets assigns the
// numbers of its events at runtime, so they differ if wxLua and this module each
// contain a static copy of wxWidgets.
static int init(lua_State* L) {
  lua_Integer id = luaL_checkinteger(L, 1);
  luaL_argcheck(L, id > 0 && id <= INT_MAX, 1, "not an event type");
  s_defaultEventID = (wxEventType)id;

  // Return the module table to allow for chaining
  lua_pushvalue(L, lua_upvalueindex(1));
  return 1;
}

// getPointer(object): returns the address of the C++ object of a wxLua object.
// Must be called in the main thread, because Bind() is not made for others.
static int getPointer(lua_State* L) {
  if (s_defaultEventID == wxID_ANY) {
    // throw an error as early as possible if wxLanesBridge is not initalized
    return luaL_error(L, "wxLanesBridge must be initialized before use.");
  }
  luaL_checktype(L, 1, LUA_TUSERDATA);

  // wxLua removes the metatable when wxWidgets destroys the object.
  if (!lua_getmetatable(L, 1)) {
    return luaL_argerror(L, 1, "object has been destroyed or is not a wxLua object");
  }
  lua_pop(L, 1);

  // Only wxEvtHandler and the classes derived from it have this method.
  lua_getfield(L, 1, "AddPendingEvent");
  if (!lua_isfunction(L, -1) || lua_rawlen(L, 1) < sizeof(void*)) {
    return luaL_argerror(L, 1, "wxLua object which can receive events expected");
  }
  lua_pop(L, 1);

  // wxLua userdata blocks contain the pointer to the C++ object at the very beginning.
  void* target = *(void**)lua_touserdata(L, 1);
  if (!target) {
    return luaL_argerror(L, 1, "object has been destroyed");
  }

  addTarget(target);

  // A lightuserdata is a plain pointer value and Lane-safe.
  lua_pushlightuserdata(L, target);
  return 1;
}

// Length of the valid UTF-8 character at the beginning of the text, or 0
static size_t getCharLength(const char* text, size_t length) {
  const unsigned char* s = (const unsigned char*)text;
  size_t n = s[0] < 0x80 ? 1 : s[0] < 0xC2 ? 0 : s[0] < 0xE0 ? 2 :
    s[0] < 0xF0 ? 3 : s[0] < 0xF5 ? 4 : 0;
  if (n > length) return 0;
  for (size_t i = 1; i < n; i++) {
    if ((s[i] & 0xC0) != 0x80) return 0;
  }
  if ((s[0] == 0xE0 && s[1] < 0xA0) ||	// longer than necessary
      (s[0] == 0xED && s[1] > 0x9F) ||	// half of a surrogate pair
      (s[0] == 0xF0 && s[1] < 0x90) ||	// longer than necessary
      (s[0] == 0xF4 && s[1] > 0x8F)) {	// beyond U+10FFFF
    return 0;
  }
  return n;
}

// Converts UTF-8. Each invalid byte becomes U+FFFD, the replacement character.
// So a message in another encoding, e.g. from Windows 7, remains readable.
static wxString toString(const char* text, size_t length) {
  wxString string = wxString::FromUTF8(text, length);
  if (string.empty() && length > 0) {
    std::string repaired;
    while (length > 0) {
      size_t n = getCharLength(text, length);
      if (n > 0) {
        repaired.append(text, n);
      } else {
        repaired.append("\xEF\xBF\xBD");
        n = 1;
      }
      text += n;
      length -= n;
    }
    string = wxString::FromUTF8(repaired.data(), repaired.size());
  }
  return string;
}

// Posts an event. Returns false if the target does not exist any more. No calls
// of the Lua API in here!
static NOINLINE bool post(void* target, const char* text, size_t length,
                          int intCommand, long extraLong) {
  wxString string = toString(text, length);
  wxCriticalSectionLocker locker(s_lock);
  if (s_targets.count(target) == 0) return false;
  wxThreadEvent* event = new wxThreadEvent(s_defaultEventID, wxID_ANY);
  event->SetString(string);
  event->SetInt(intCommand);
  event->SetExtraLong(extraLong);
  // Unlike wxPostEvent(), this function is made for other threads. It takes
  // ownership of the event.
  wxQueueEvent(static_cast<wxEvtHandler*>(target), event);
  return true;
}

// Reads an optional integer field of the data table at index 2
static lua_Integer getIntegerField(lua_State* L, const char* name,
                                   lua_Integer min, lua_Integer max) {
  lua_Integer value = 0;
  if (lua_getfield(L, 2, name) != LUA_TNIL) {
    int isInteger;
    value = lua_tointegerx(L, -1, &isInteger);
    if (!isInteger) {
      if (lua_isnumber(L, -1)) {
        luaL_error(L, "wxLanesBridge: Field '%s' must be an integer in the valid range.", name);
      }
      luaL_error(L, "wxLanesBridge: Field '%s' must be an integer, got %s.",
                 name, luaL_typename(L, -1));
    }
    if (value < min || value > max) {
      luaL_error(L, "wxLanesBridge: Field '%s' is out of range (%I to %I).",
                 name, (LUAI_UACINT)min, (LUAI_UACINT)max);
    }
  }
  lua_pop(L, 1);
  return value;
}

// postEvent(pointer [, data]): sends a wxThreadEvent, may be called in any thread
static int postEvent(lua_State* L) {
  // Ensure the bridge was initialized
  if (s_defaultEventID == wxID_ANY) {
    return luaL_error(L, "wxLanesBridge: Error - Call init() before postEvent().");
  }

  // First (mandatory) argument must be lightuserdata
  if (!lua_islightuserdata(L, 1)) {
    return luaL_error(L, "wxLanesBridge: Argument 1 must be lightuserdata (e.g. a wxWindow pointer)");
  }

  // Second (optional) argument must be a table
  if (!lua_isnoneornil(L, 2) && !lua_istable(L, 2)) {
    return luaL_error(L, "wxLanesBridge: Optional argument 2 must be a table.");
  }

  // The data table { s="...", i=..., l=... }. Its indices are aligned to the
  // available wxWidgets member functions for a wxThreadEvent:
  // void SetExtraLong(long extraLong);
  // void SetInt(int intCommand);
  // void SetString(const wxString &string);
  const char* text = "";
  size_t length = 0;
  int intCommand = 0;
  long extraLong = 0;
  if (lua_istable(L, 2)) {
    intCommand = (int)getIntegerField(L, "i", INT_MIN, INT_MAX);
    extraLong = (long)getIntegerField(L, "l", LONG_MIN, LONG_MAX);
    if (lua_getfield(L, 2, "s") != LUA_TNIL) {
      text = lua_tolstring(L, -1, &length);
      if (!text) {
        return luaL_error(L, "wxLanesBridge: Field 's' must be a string, got %s.",
                          luaL_typename(L, -1));
      }
      if (memchr(text, 0, length)) {
        return luaL_error(L, "wxLanesBridge: Field 's' contains a NUL byte.");
      }
    }
  }

  // The text stays on the Lua stack until the event has its own copy.
  bool posted = post(lua_touserdata(L, 1), text, length, intCommand, extraLong);
  lua_pushboolean(L, posted);
  return 1;
}

static const luaL_Reg bridge_funcs[] = {
  {"init", init},
  {"getPointer", getPointer},
  {"postEvent", postEvent},
  {NULL, NULL}
};

extern "C" {
LUA_API int luaopen_wxLanesBridge(lua_State* L) {
  pinLibrary();
  luaL_newlibtable(L, bridge_funcs);
  lua_pushvalue(L, -1);	// init() returns the module table
  luaL_setfuncs(L, bridge_funcs, 1);
  lua_pushliteral(L, "wxLanesBridge " STRING(WXLANESBRIDGE_VERSION));
  lua_setfield(L, -2, "_VERSION");
  return 1;
}
}
