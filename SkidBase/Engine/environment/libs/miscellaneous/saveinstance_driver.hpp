#pragma once

namespace Miscellaneous::SaveInstanceImpl
{
    inline constexpr const char SnapshotDriver[] = R"LUA(
local beginSnapshot, pause, gameRoot = ...
local function save(root, options)
    if root == nil then root = gameRoot end
    local step, finish = beginSnapshot(root, options)
    while not step() do pause() end
    return finish()
end
return save, function(options) return save(gameRoot, options) end
)LUA";
}
