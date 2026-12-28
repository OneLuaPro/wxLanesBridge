-- Tests of wxLanesBridge. They need wxLua and Lanes, but show no window:
--   lua test_wxLanesBridge.lua

local wx = require "wx"
local lanes = require("lanes").configure()
local loaded = require "wxLanesBridge"
local app = wx.wxGetApp()

-- Some tests end their program in a special way, so each of them runs in a
-- process of its own.
local child = arg[1] == "--child" and arg[2]

local windows = package.config:sub(1, 1) == "\\"
local passed, failed = 0, 0

local function report(ok, name, detail)
   print(("%-6s %-38s %s"):format(ok and "ok" or "FAILED", name, detail or ""))
   if ok then passed = passed + 1 else failed = failed + 1 end
end

local function refuses(name, text, func, ...)
   local ok, err = pcall(func, ...)
   report(not ok and tostring(err):find(text, 1, true) ~= nil, name,
          ok and "no error" or tostring(err))
end

-- before init()
if not child then
   refuses("getPointer() before init()", "must be initialized",
           loaded.getPointer, app)
   refuses("postEvent() before init()", "Call init()", loaded.postEvent, nil)
   refuses("init() with a wrong type", "number expected", loaded.init, "x")
   refuses("init() without an event type", "not an event type", loaded.init, 0)
end
local bridge = loaded.init(wx.wxEVT_THREAD)

if child == "queue" then
   -- the program ends while an event waits for the application
   bridge.postEvent(bridge.getPointer(app), { s = "never delivered" })
   print("alive")
   return
end

local frame = wx.wxFrame(wx.NULL, wx.wxID_ANY, "wxLanesBridge")
local pointer = bridge.getPointer(frame)

-- Runs the event loop until the condition is met, at most for some seconds
local function waitFor(condition, seconds)
   local ticks = 0
   local timer = wx.wxTimer(frame, 1)
   frame:Connect(1, wx.wxEVT_TIMER, function()
      ticks = ticks + 1
      if condition() or ticks > seconds * 100 then
         timer:Stop()
         app:ExitMainLoop()
      end
   end)
   timer:Start(10)
   app:MainLoop()
   return condition()
end

-- Posts events until the target is gone, at most for some seconds
local function postUntilGone(target, seconds)
   local lane = require "lanes"
   local post = require("wxLanesBridge").postEvent
   local finish = lane.now_secs() + seconds
   local count = 0
   while lane.now_secs() < finish do
      if not post(target, { s = "event " .. count, i = count }) then
         return "gone", count
      end
      count = count + 1
      if count % 20 == 0 then lane.sleep(0.001) end
   end
   return "time is up", count
end
local startPosting = lanes.gen("*", postUntilGone)

if child == "exit" then
   -- the program ends without closing Lua while lanes are at work
   for _ = 1, 4 do startPosting(pointer, 60) end
   waitFor(function() return false end, 0.2)
   print("alive")
   io.stdout:flush()
   os.exit(0)
end

local function survives(name, mode)
   local command = ('"%s" "%s" --child %s'):format(arg[-1], arg[0], mode)
   if windows then              -- cmd.exe removes the outer quotes
      command = '"' .. command .. '"'
   end
   local pipe = assert(io.popen(command))
   local output = pipe:read("*a")
   local ok, _, code = pipe:close()
   report(ok == true and output:find("alive", 1, true) ~= nil, name,
          "exit code " .. tostring(code))
end

report(bridge == loaded, "init() returns the module")
report(bridge._VERSION:find("^wxLanesBridge %d+%.%d+%.%d+$") ~= nil,
       "_VERSION", bridge._VERSION)

-- values
local events = {}
frame:Connect(wx.wxEVT_THREAD, function(event)
   events[#events + 1] = { event:GetString(), event:GetInt(),
                           event:GetExtraLong() }
end)

local LONG = ("0123456789"):rep(100000)
local values = {
   { "no table",            nil,                              "", 0, 0 },
   { "empty table",         {},                               "", 0, 0 },
   { "text, i and l",       { s = "Größe Ω 😀", i = 42, l = 1000000 },
                            "Größe Ω 😀", 42, 1000000 },
   { "empty text",          { s = "" },                       "", 0, 0 },
   { "one million bytes",   { s = LONG },                     LONG, 0, 0 },
   { "limits of 32 bit",    { i = -2^31, l = 2^31 - 1 },
                            "", -2^31, 2^31 - 1 },
   { "whole number as float", { i = 7.0, l = -1.0 },          "", 7, -1 },
   { "numbers as text",     { s = 12, i = "7" },              "12", 7, 0 },
   { "text which is not UTF-8", { s = "a\xfcb\xc3 \xe2\x82\xac\xed\xa0\x80\xf0" },
                            "a\u{FFFD}b\u{FFFD} €" .. ("\u{FFFD}"):rep(4), 0, 0 },
   { "inherited fields",    setmetatable({}, { __index = { s = "x", i = 1 } }),
                            "x", 1, 0 },
}
for _, value in ipairs(values) do
   value.posted = bridge.postEvent(pointer, value[2])
end
waitFor(function() return #events >= #values end, 5)
for index, value in ipairs(values) do
   local event = events[index] or {}
   report(value.posted == true and event[1] == value[3]
          and event[2] == value[4] and event[3] == value[5], value[1])
end

local post = bridge.postEvent
refuses("text with a NUL byte", "NUL byte", post, pointer, { s = "a\0b" })
refuses("table as text", "must be a string", post, pointer, { s = {} })
refuses("fraction", "must be an integer", post, pointer, { i = 1.5 })
refuses("i too large", "out of range", post, pointer, { i = 1 << 31 })
refuses("i too small", "out of range", post, pointer, { i = -(1 << 31) - 1 })
refuses("number beyond 64 bit", "must be an integer", post, pointer,
        { l = 2^70 })
if windows then
   refuses("l too large", "out of range", post, pointer, { l = 1 << 31 })
end
refuses("boolean as number", "got boolean", post, pointer, { i = true })
refuses("no pointer", "Argument 1", post)
refuses("wxLua object as pointer", "Argument 1", post, frame)
refuses("text instead of a table", "argument 2", post, pointer, "text")
refuses("error in a metamethod", "mine", post, pointer,
        setmetatable({ s = LONG }, { __index = function() error "mine" end }))

-- objects
local object = "object which can receive events"
refuses("pointer of a file", "bad argument #1", bridge.getPointer, io.stdout)
refuses("pointer of a bitmap", object, bridge.getPointer, wx.wxBitmap(3, 3))
refuses("pointer of a pointer", "bad argument #1", bridge.getPointer, pointer)
refuses("pointer of a table", "bad argument #1", bridge.getPointer, {})
refuses("pointer of nothing", "bad argument #1", bridge.getPointer)
report(bridge.getPointer(frame) == pointer, "same object, same pointer")
report(post(bridge.getPointer(app), { s = "app" }) == true,
       "application as target")

-- objects which are destroyed while a lane posts to them
local panel = wx.wxPanel(frame, wx.wxID_ANY)
local control = wx.wxTextCtrl(panel, wx.wxID_ANY, "")
local target = bridge.getPointer(control)
report(post(target) == true, "control exists")
control:Destroy()
report(post(target) == false, "control has been destroyed")
refuses("pointer of a destroyed control", "destroyed", bridge.getPointer,
        control)

local rounds, gone, total = 30, 0, 0
for _ = 1, rounds do
   local window = wx.wxFrame(frame, wx.wxID_ANY, "")
   local text = wx.wxTextCtrl(window, wx.wxID_ANY, "")
   local received = 0
   text:Connect(wx.wxEVT_THREAD, function() received = received + 1 end)
   local threads = {}
   for index = 1, 4 do
      threads[index] = startPosting(bridge.getPointer(text), 10)
   end
   waitFor(function() return received >= 20 end, 10)
   window:Destroy()             -- wxWidgets deletes it in the event loop
   waitFor(function()
      for _, thread in ipairs(threads) do
         if thread.status ~= "done" then return false end
      end
      return true
   end, 12)
   for _, thread in ipairs(threads) do
      local result, posted = thread:join(5)
      -- since version 4 Lanes puts true in front of the results
      if result == true then result, posted = select(2, thread:join(5)) end
      if result == "gone" then gone = gone + 1 end
      total = total + (posted or 0)
   end
end
report(gone == 4 * rounds, "windows closed while lanes post",
       ("%d of %d lanes noticed it, %d events"):format(gone, 4 * rounds, total))

-- many events from several lanes at the same time
events = {}
local THREADS, EVENTS = 8, 2000
local many = lanes.gen("*", function(goal, number)
   local send = require("wxLanesBridge").postEvent
   for index = 1, EVENTS do
      assert(send(goal, { s = number .. ":" .. index, i = index, l = number }))
   end
   return true
end)
for number = 1, THREADS do many(pointer, number) end
waitFor(function() return #events >= THREADS * EVENTS end, 30)
local last, right = {}, #events == THREADS * EVENTS
for _, event in ipairs(events) do
   local number, index = event[3], event[2]
   right = right and event[1] == ("%d:%d"):format(number, index)
      and index == (last[number] or 0) + 1
   last[number] = index
end
report(right, "8 lanes at the same time", #events .. " events")

survives("program ends with a waiting event", "queue")
survives("os.exit() while lanes post", "exit")

-- wxWidgets deletes the window in the event loop, which then ends
frame:Destroy()
app:MainLoop()
print(("\n%d passed, %d failed"):format(passed, failed))
os.exit(failed == 0 and 0 or 1, true)
