-- Installs dfplex from its Steam Workshop mod: copies the plugin into DFHack's hack/plugins and loads it.
--@ module = true
--[====[
dfplex-install
==============
DFHack only loads native plugins from its own hack/plugins folder, while a Workshop mod is
just files in Steam's workshop folder. DFHack loads every mod script as a module when it
starts, so this script runs by itself on the title screen: it copies the plugin for this
system from the mod into hack/plugins (only if it is missing or different) and loads it.
Nothing needs to be added to a world.

Run ``dfplex-install`` to see what it did, or to try again.
]====]

local MOD_ID = 'dfplex'
local BUILDS = {
    linux = {dir='linux64', file='dfplex.plug.so'},
    windows = {dir='win64', file='dfplex.plug.dll'},
}

-- persists while this file is unchanged (DFHack keeps script environments)
result = result or nil
fallback_bound = fallback_bound or false

local function read_file(path)
    local f = io.open(path, 'rb')
    if not f then return nil end
    local data = f:read('a')
    f:close()
    return data
end

local function write_file(path, data)
    local f, err = io.open(path, 'wb')
    if not f then return false, err end
    local ok, werr = f:write(data)
    local cok, cerr = f:close()
    if not ok then return false, werr end
    if not cok then return false, cerr end
    return true
end

local function read_manifest(path)
    local m = {}
    for line in (read_file(path) or ''):gmatch('[^\r\n]+') do
        local k, v = line:match('^%s*([%w_]+)%s*=%s*(.-)%s*$')
        if k then m[k] = v end
    end
    return m
end

local function mod_dir()
    local ok, path = pcall(function()
        return require('script-manager').getModSourcePath(MOD_ID)
    end)
    if ok and path then return (path:gsub('[/\\]+$', '')) end
    -- this file is <mod>/scripts_modinstalled/dfplex-install.lua
    local src = debug.getinfo(1, 'S').source:gsub('^@', '')
    return src:match('^(.*)[/\\]scripts_modinstalled[/\\]')
end

local function plugin_state()
    local out = dfhack.run_command_silent('plug', MOD_ID) or ''
    return out:match('\n%s*' .. MOD_ID .. '%s+(%a+)') or out:match('^%s*' .. MOD_ID .. '%s+(%a+)')
end

-- Any dfplex command makes the plugin bind Ctrl-Shift-M; a plugin loaded after DFHack's
-- startup never sees the startup event it would otherwise do that on.
local function loaded()
    if plugin_state() ~= 'loaded' then return false end
    dfhack.run_command_silent(MOD_ID, 'status')
    return true
end

local function load_plugin()
    dfhack.run_command_silent('load', MOD_ID)
    return loaded()
end

-- Puts data at dst without ever writing into the existing file: Windows refuses to delete or
-- overwrite a DLL that is loaded but allows renaming it, and on Linux the loaded copy keeps its
-- old inode. The old file ends up as dst.old, deleted now or on the next start.
local function replace_file(dst, data)
    local tmp, old = dst .. '.new', dst .. '.old'
    os.remove(old)
    local ok, err = write_file(tmp, data)
    if not ok then
        os.remove(tmp)
        return false, ('cannot write %s: %s'):format(tmp, err)
    end
    local had_old = dfhack.filesystem.exists(dst)
    if had_old then
        local rok, rerr = os.rename(dst, old)
        if not rok then
            os.remove(tmp)
            return false, ('cannot move the old %s aside: %s'):format(dst, rerr)
        end
    end
    local rok, rerr = os.rename(tmp, dst)
    if not rok then
        if had_old then os.rename(old, dst) end
        os.remove(tmp)
        return false, ('cannot put the new plugin in place: %s'):format(rerr)
    end
    os.remove(old)
    return true
end

local function install()
    local build = BUILDS[dfhack.getOSType()]
    if not build then
        return 'error', ('dfplex has no build for %s.'):format(dfhack.getOSType())
    end
    local dir = mod_dir()
    if not dir then return 'error', 'cannot find the dfplex mod folder.' end
    local manifest = read_manifest(dir .. '/plugin/manifest.txt')
    local version = manifest.version or '?'
    local have = dfhack.getDFHackVersion()
    if manifest.dfhack ~= have then
        return 'mismatch', ('dfplex %s is built for DFHack %s, but this is DFHack %s. It works ' ..
            'again once dfplex is updated for this version; there is nothing to do until then.')
            :format(version, manifest.dfhack or '?', have)
    end
    local src = ('%s/plugin/%s/%s'):format(dir, build.dir, build.file)
    local data = read_file(src)
    if not data then return 'error', ('the mod is missing %s.'):format(src) end
    local dst = ('%s/plugins/%s'):format((tostring(dfhack.getHackPath()):gsub('[/\\]+$', '')), build.file)
    os.remove(dst .. '.old') -- left behind by an update while Windows still had the old one loaded

    if read_file(dst) == data then
        if loaded() or load_plugin() then
            return 'ok', ('dfplex %s is installed and loaded.'):format(version)
        end
        return 'error', 'dfplex is installed but did not load; see the DFHack console.'
    end

    local was_loaded = plugin_state() == 'loaded'
    if was_loaded and dfhack.isWorldLoaded() then
        return 'error', 'a different dfplex is running; run dfplex-install again on the title screen.'
    end
    local ok, err = replace_file(dst, data)
    if not ok then return 'error', err end
    if was_loaded then
        dfhack.run_command_silent('unload', MOD_ID)
        if plugin_state() == 'loaded' then
            return 'restart', ('dfplex %s is installed. Restart Dwarf Fortress to switch to it.')
                :format(version)
        end
    end
    if load_plugin() then
        return 'ok', ('dfplex %s installed and loaded. Press Ctrl-Shift-M.'):format(version)
    end
    return 'error', ('dfplex %s was copied to %s but did not load; see the DFHack console.')
        :format(version, dst)
end

local function run()
    local ok, state, msg = pcall(install)
    if not ok then state, msg = 'error', tostring(state) end
    result = {state=state, message=msg}
    if state == 'ok' then
        print('dfplex-install: ' .. msg)
        if fallback_bound then
            -- hand Ctrl-Shift-M back to the dfplex window (the binding the plugin itself makes)
            dfhack.run_command_silent('keybinding', 'set', 'Ctrl-Shift-M', 'gui/dfplex')
            fallback_bound = false
        end
    else
        dfhack.printerr('dfplex-install: ' .. msg)
        if plugin_state() ~= 'loaded' then
            -- without the plugin nothing else owns Ctrl-Shift-M: make it explain instead
            dfhack.run_command_silent('keybinding', 'add', 'Ctrl-Shift-M', 'dfplex-install')
            fallback_bound = true
        end
    end
    return result
end

if dfhack_flags.module then
    -- DFHack's startup scan; wait one frame so the work happens outside its state-change handling
    if not dfhack.isWorldLoaded() then
        dfhack.timeout(1, 'frames', run)
    end
    return
end

-- DFHack's message box does not wrap
local function wrap(text, width)
    local lines, line = {}, ''
    for word in text:gmatch('%S+') do
        if #line > 0 and #line + 1 + #word > width then
            table.insert(lines, line)
            line = word
        else
            line = #line > 0 and (line .. ' ' .. word) or word
        end
    end
    if #line > 0 then table.insert(lines, line) end
    return table.concat(lines, NEWLINE)
end

local r = run()
if r.state ~= 'ok' then
    require('gui.dialogs').showMessage('dfplex', wrap(r.message, 60),
        r.state == 'restart' and COLOR_YELLOW or COLOR_LIGHTRED)
end
