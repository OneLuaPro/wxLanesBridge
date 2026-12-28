# wxLanesBridge

Threads for programs with a window: `wxLanesBridge` lets a lane of [Lanes](https://github.com/OneLuaPro/lanes) send messages to a window of [wxLua](https://github.com/OneLuaPro/wxlua). A long calculation, a download or a measurement runs in the lane, the window shows the progress and does not freeze. It runs on Windows and [Linux](#linux) with the same functions. The version for Windows is part of [OneLuaPro](https://github.com/OneLuaPro).

Only the main thread of a program may use the windows of wxWidgets. A lane is a thread of its own, so it must not call `label:SetLabel()` or similar functions. Instead it sends an event with a text and two numbers. wxWidgets puts the event into the queue of the main thread, which then calls your function for it.

## Example

```lua
local wx = require "wx"
local lanes = require("lanes").configure()
local bridge = require("wxLanesBridge").init(wx.wxEVT_THREAD)

-- Runs in the lane. It cannot use wx or the variables of the main program,
-- so it loads its modules itself and receives everything else as argument.
local function work(target, count)
   local lanes = require "lanes"
   local bridge = require "wxLanesBridge"
   for i = 1, count do
      lanes.sleep(0.05)         -- the real work belongs here
      if not bridge.postEvent(target, { s = "Step " .. i, i = i }) then
         return                 -- the user has closed the window
      end
   end
   bridge.postEvent(target, { s = "Finished", i = count })
end

local frame = wx.wxFrame(wx.NULL, wx.wxID_ANY, "Work in a lane")
local gauge = wx.wxGauge(frame, wx.wxID_ANY, 100)
frame:CreateStatusBar()

-- Runs in the main thread, once for each event
frame:Connect(wx.wxEVT_THREAD, function(event)
   gauge:SetValue(event:GetInt())
   frame:SetStatusText(event:GetString())
end)

frame:Show()
lanes.gen("*", work)(bridge.getPointer(frame), 100)
wx.wxGetApp():MainLoop()
```

The five steps are the same in every program:

1. The main program loads `wx`, `lanes` and `wxLanesBridge` and calls [`init`](#initid).
2. It connects a function to the event `wx.wxEVT_THREAD` of a window or control.
3. It asks for the pointer of this object with [`getPointer`](#getpointerobject) and passes it to the lane.
4. The lane loads `wxLanesBridge`, too, and sends events with [`postEvent`](#posteventpointer--data).
5. If `postEvent` returns `false`, the window is gone and the lane can end.

[DistroCheck](https://github.com/OneLuaPro/distro/tree/master/DistroCheck), the program that checks an installation of OneLuaPro, is a larger example with many controls.

## Functions

### init(id)

Prepares the bridge for the whole program, including all lanes. Call it once in the main program with `wx.wxEVT_THREAD`, before any other function of the bridge. It returns the module, so it fits into the line with `require`:

```lua
local bridge = require("wxLanesBridge").init(wx.wxEVT_THREAD)
```

The reason for this function: wxWidgets assigns the numbers of its events when the program runs. If wxLua and the bridge each contain a copy of wxWidgets, as in OneLuaPro, these copies assign different numbers. `init` tells the bridge the number that wxLua uses.

### getPointer(object)

Returns the pointer of a wxLua object as light userdata. A lane accepts it as argument, unlike the object itself.

```lua
local target = bridge.getPointer(frame)
```

Call it in the main program. The object must be able to receive events. All windows, controls, menus and timers can, and so can the application, `wx.wxGetApp()`. Anything else is an error, for example a `wxBitmap` or an object that has already been destroyed.

### postEvent(pointer [, data])

Sends an event to an object. It returns at once and does not wait until the event has been handled. Every lane and the main program may call it.

| Parameter | Meaning                                                      |
| --------- | ------------------------------------------------------------ |
| `pointer` | The result of `getPointer`                                   |
| `data`    | Optional table with the content of the event, see below      |

| Field of `data` | Function of the event | Content                                                      |
| --------------- | --------------------- | ------------------------------------------------------------ |
| `s`             | `GetString()`         | Text in UTF-8 of any length, without NUL bytes               |
| `i`             | `GetInt()`            | Integer with 32 bits                                         |
| `l`             | `GetExtraLong()`      | Integer with 32 bits on Windows and 64 bits on 64-bit Linux  |

A missing field arrives as an empty text or as 0. The bridge ignores fields with other names.

It returns `true` if the event has been sent, and `false` if the object does not exist any more, usually because the user has closed the window.

```lua
bridge.postEvent(target)                              -- only a signal
bridge.postEvent(target, { s = "Finished", i = 100 })
```

### _VERSION

The name and version of the module as text, for example `wxLanesBridge 1.1.0`.

## Errors

A destroyed object is not an error, `postEvent` returns `false`. Everything else is a mistake in the script and raises a Lua error:

- a call of `getPointer` or `postEvent` before `init`
- an argument or a field of the wrong type, for example a wxLua object instead of its pointer
- a number with a fraction or out of range, a text with a NUL byte

An error in a lane does not appear on the screen, the lane just ends. The program finds out if the lane catches the error and sends it to the window:

```lua
local function guarded(target, ...)
   local ok, message = pcall(work, target, ...)
   if not ok then
      require("wxLanesBridge").postEvent(target, { s = "Error: " .. message })
   end
end
```

The message has no line number, because Lanes removes this information by default. `require("lanes").configure { strip_functions = false }` keeps it.

## Points to note

- Connect the function to the same object whose pointer the lane uses. The event does not go on to the parent window.
- The events of one lane arrive in the order in which they were sent.
- Events need the event loop. As long as the main program does not run `MainLoop()` or is busy itself, they wait in the queue.
- Do not send more events than a user can see. Too many keep the main thread busy, and the window reacts slowly.
- Bytes that are not valid UTF-8 arrive as U+FFFD, the replacement character `�`.
- On Windows, `os.time()` fits into `l` until January 2038.
- wxWidgets may create a new object at the address of a destroyed one. If you call `getPointer` for the new object, an old pointer with the same address reaches it, too.

## Requirements

- wxLua must know the class `wxThreadEvent`. The wxLua of OneLuaPro does. The original [wxLua](https://github.com/pkulchenko/wxlua) contains it since September 2026, but its latest release 3.2.0.2 does not.
- wxLua and the bridge must be built with the same version of wxWidgets.

## Linux

Build the bridge with CMake 3.23 or later and gcc or clang. It needs Lua from [OneLuaPro/lua](https://github.com/OneLuaPro/lua), here in `$HOME/lua-5.5`, and the wxWidgets with which wxLua was built:

```
cmake -S . -B build -DLUA_HINTS=$HOME/lua-5.5 -DCMAKE_INSTALL_PREFIX=$HOME/lua-5.5
cmake --build build
cmake --install build
```

CMake asks the script `wx-config` for wxWidgets:

- wxWidgets of the system, for example the package `libwxgtk3.2-dev` of Debian and Ubuntu: there is nothing else to do.
- Another wxWidgets, shared or static: add `-DwxWidgets_CONFIG_EXECUTABLE=<prefix>/bin/wx-config` to the first command. Static libraries must consist of position-independent code. This is the default if wxWidgets was built with CMake, its `configure` script needs `CFLAGS=-fPIC CXXFLAGS=-fPIC`.

The bridge uses only the base library of wxWidgets, not GTK. If [pandoc](https://pandoc.org) is installed, this manual is created as `wxLanesBridge.html`.

## Changes in version 1.1.0

- `postEvent` returns `true` or `false`. An event to a destroyed window or control crashed the program before.
- `getPointer` accepts only objects that can receive events. Before, it returned a useless pointer for other objects, and `postEvent` crashed with it.
- Numbers with a fraction or out of range, fields of the wrong type and NUL bytes are errors. Before, they arrived as 0, as another number or as a shorter text.
- Text that is not valid UTF-8 no longer arrives as an empty text.
- The end of a program with waiting events no longer crashes.
- The bridge runs on Linux.
- This manual replaces the pages made by LDoc.

## Tests

The [repository](https://github.com/OneLuaPro/wxLanesBridge) contains `test/test_wxLanesBridge.lua`, which needs wxLua and Lanes and shows no window:

```
lua test/test_wxLanesBridge.lua
```

On Linux it needs a display, `xvfb-run` provides one if there is none.

## License

`wxLanesBridge` is covered by the [MIT license](https://github.com/OneLuaPro/wxLanesBridge/blob/master/LICENSE).
