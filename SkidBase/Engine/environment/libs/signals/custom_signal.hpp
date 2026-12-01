#pragma once
namespace Signals
{
    inline constexpr const char CustomSignalFactory[] = R"LUA(
local spawn = ...
local states = setmetatable({}, {__mode = "k"})
local methods = {}
local function connect(signal, callback, once)
    assert(type(callback) == "function", "callback must be a function")
    local state = assert(states[signal], "invalid signal")
    local entry = {callback = callback, connected = true, once = once}
    table.insert(state, entry)
    local function disconnect()
        entry.connected = false
        entry.callback = nil
    end
    return setmetatable({}, {
        __index = function(_, key)
            if key == "Connected" then return entry.connected end
            if key == "Disconnect" then return disconnect end
        end,
        __newindex = function() error("connection is read-only", 2) end,
        __metatable = "SkidBase V2 connection",
    })
end
function methods:Connect(callback) return connect(self, callback, false) end
function methods:Once(callback) return connect(self, callback, true) end
function methods:Fire(...)
    local state = assert(states[self], "invalid signal")
    local snapshot = table.clone(state)
    for _, entry in ipairs(snapshot) do
        if entry.connected then
            local callback = entry.callback
            if entry.once then entry.connected = false; entry.callback = nil end
            spawn(callback, ...)
        end
    end
    local write = 1
    for read = 1, #state do
        local entry = state[read]
        if entry.connected then state[write] = entry; write += 1 end
    end
    for index = #state, write, -1 do state[index] = nil end
end
function methods:Wait()
    assert(coroutine.isyieldable(), "signal Wait requires a yieldable coroutine")
    local waiting = coroutine.running()
    self:Once(function(...) spawn(waiting, ...) end)
    return coroutine.yield()
end
local meta = {__index = methods, __metatable = "SkidBase V2 signal"}
local function new()
    local signal = setmetatable({}, meta)
    states[signal] = {}
    return signal
end
table.freeze(methods)
return table.freeze({new = new})
)LUA";
}
