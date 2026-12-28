/*
MIT License

Copyright (c) 2026 Kritzel Kratzel for OneLuaPro

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in 
the Software without restriction, including without limitation the rights to 
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
the Software, and to permit persons to whom the Software is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all 
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/

/**
 * @module wxLanesBridge
 *
 * Module for bridging wxLua and Lua Lanes.
 *
 * **COMPATIBILITY REQUIREMENT**
 * This module requires a custom-built version of wxLua. You must manually 
 * enable `wxThreadEvent` support in the following binding file:
 * `wxLua/bindings/wxwidgets/wxcore_event.i`
 *
 * Add this code to the file ...
 *
 *    class %delete wxThreadEvent : public wxEvent
 *    {
 *        %wxEventType wxEVT_THREAD
 *        wxThreadEvent(wxEventType eventType = wxEVT_THREAD, int id = wxID_ANY);
 *        long GetExtraLong();
 *        int GetInt();
 *        wxString GetString();
 *        void SetExtraLong(long extraLong);
 *        void SetInt(int intCommand);
 *        void SetString(const wxString &string);
 *    };
 *
 * ... and regenerate the bindings before building wxLua.
 * Without this modification, the GUI thread cannot process bridge events.
 */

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
#define _VERSION "wxLanesBridge 1.0.1"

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

/**
 * Initializes the wxLanesBridge module by setting the process-wide 
 * `wxThreadEvent` ID. 
 * 
 * This is a necessary requirement when both the wxLua and
 * wxLanesBridge DLLs are linked against a static version of the wxWidgets library.
 * In this configuration, each DLL maintains its own static wxWidgets instance.
 * 
 * Since wxWidgets' internal event IDs (declared via `wxDECLARE_EVENT()` and 
 * `wxDEFINE_EVENT()`) are generated dynamically at runtime using `wxNewEventType()`,
 * the integer values for constants like `wxEVT_THREAD` may differ between the two 
 * DLLs depending on the order of initialization.
 *
 * This function resolves the 
 * discrepancy by injecting the correct ID from the main GUI thread into the 
 * bridge's shared memory. It must be called once before any lane attempts 
 * to use the bridge, ideally immediately after the initial `require` statement, 
 * as shown in the usage example.
 * @function bridge.init
 * @tparam integer id The runtime-defined `wxEVT_THREAD` ID from wxLua.
 * @treturn table self The bridge module table to allow for method chaining.
 * @usage
 * -- In main GUI thread
 * local wx = require("wx")
 * local bridge = require("wxLanesBridge").init(wx.wxEVT_THREAD)
 *
 * -- In worker thread (static ID is already shared in process memory)
 * local bridge = require("wxLanesBridge")
 */
static int init(lua_State* L) {
  lua_Integer id = luaL_checkinteger(L, 1);
  luaL_argcheck(L, id > 0 && id <= INT_MAX, 1, "not an event type");
  s_defaultEventID = (wxEventType)id;

  // Return the module table to allow for chaining
  lua_pushvalue(L, lua_upvalueindex(1));
  return 1;
}

/**
 * Extracts the raw C++ memory address from a wxLua userdata object.
 *
 * This function is essential for cross-thread communication with Lua Lanes. 
 * Since complex wxLua userdata objects cannot be safely shared between threads 
 * (Lanes), this function converts them into 'lightuserdata' (a raw C pointer).
 * Call it in the GUI thread. The bridge remembers the object until wxWidgets
 * destroys it, so @{bridge.postEvent} never uses a pointer to a destroyed object.
 *
 * @function bridge.getPointer
 * @tparam userdata obj The wxLua object (e.g., a wxWindow, wxFrame, or wxButton). It must
 * be able to receive events, i.e. its class must be derived from wxEvtHandler.
 * @treturn lightuserdata The raw C++ pointer address.
 * @raise Throws an error if the bridge has not been initialized via @{bridge.init}, if obj is
 * something else or if it has already been destroyed.
 * @usage
 * -- Get a thread-safe pointer to pass into a Lane
 * local frame = wx.wxFrame(wx.NULL, wx.wxID_ANY, "My Frame")
 * local ptr = bridge.getPointer(frame)
 * -- The 'ptr' can now be safely passed as an argument to a lane function.
 */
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

/**
 * Posts a wxThreadEvent to the main GUI thread.
 * 
 * This function sends an event to the specified wxWidgets object pointer. It requires 
 * the bridge to be initialized via @{bridge.init}. The optional data table allows passing 
 * additional information to the event handler in the GUI thread.
 *
 * @function bridge.postEvent
 * @tparam lightuserdata objPtr The pointer to the target wxLua object (received from the GUI thread).
 * @tparam[opt] table data Optional data table to populate the event fields:
 * @tparam[opt] string data.s Maps to `event:SetString()`. UTF-8 without NUL bytes, invalid bytes
 * arrive as U+FFFD (the replacement character).
 * @tparam[opt] integer data.i Maps to `event:SetInt()` (32 bit).
 * @tparam[opt] integer data.l Maps to `event:SetExtraLong()` (32 bit on Windows, 64 bit on 64-bit Linux).
 * @treturn boolean true if the event has been posted, false if the target object does not exist any more.
 * @raise Throws an error if Argument 1 is not lightuserdata, Argument 2 is not a table, if a field has
 * the wrong type or does not fit, or if the bridge has not been initialized.
 * @usage
 * -- Example: Sending a complex update from a worker lane
 * bridge.postEvent(objPtr, { 
 *     s = "Calculation finished", 
 *     i = 100, 
 *     l = os.time() 
 * })
 *
 * -- Example: Just triggering the event ("ringing the doorbell")
 * bridge.postEvent(objPtr)
 *
 * -- Example: End the work when the user has closed the window
 * if not bridge.postEvent(objPtr, { i = percent }) then return end
 */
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
  lua_pushliteral(L,_VERSION);
  lua_setfield(L,-2,"_VERSION");
  return 1;
}
}
