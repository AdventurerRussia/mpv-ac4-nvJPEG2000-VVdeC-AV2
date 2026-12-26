-- Focused regression tests for the portable autotuner, run with LuaJIT.
local source_path = assert(arg[1])
local cache_path = "test-cache.json"
local current_threads = 7
local current_pause = false
local pause_set_calls = 0
local mp = {
    get_property = function(_, default) return default end,
    get_property_bool = function(name, default)
        if name == "pause" then return current_pause end
        return default
    end,
    get_property_number = function() return current_threads end,
    set_property_number = function(_, value) current_threads = value; return true end,
    set_property_bool = function(name, value)
        if name == "pause" then
            current_pause = value == true
            pause_set_calls = pause_set_calls + 1
            return true
        end
        return false, "unknown property"
    end,
    register_event = function() end,
    add_hook = function() end,
    add_key_binding = function() end,
    osd_message = function() end,
    get_time = function() return 0 end,
    add_timeout = function() return {kill = function() end} end,
}
local utils = {
    format_json = function() return "valid" end,
    parse_json = function(raw)
        if raw == "valid" then return {version = 7, entries = {}} end
        if raw == "no-codec" then return {streams = {{}}} end
        if raw == "h264" then return {streams = {{codec_name = "h264"}}} end
    end,
}
package.preload["mp"] = function() return mp end
package.preload["mp.msg"] = function()
    return {info = function() end, warn = function() end, debug = function() end, verbose = function() end}
end
package.preload["mp.utils"] = function() return utils end
package.preload["mp.options"] = function() return {read_options = function() end} end
local file = assert(io.open(source_path, "rb"))
local source = assert(file:read("*a")); assert(file:close())
local exported = [[
return {
    save_cache = save_cache, read_cache_file = read_cache_file,
    apply_threads = apply_threads, restore_override = restore_override,
    pause_for_probe = pause_for_probe, restore_probe_pause = restore_probe_pause,
    pause_state = pause_state,
    update_zero_copy_report = update_zero_copy_report,
    report_state = function() return report_state end,
    capture_power_profile_log = capture_power_profile_log,
    power_profile = function() return power_profile end,
    parse_stream = parse_stream,
}
]]
local chunk = assert(loadstring(source .. "\n" .. exported, "@" .. source_path))
local api = chunk()
local backup = cache_path .. ".bak"
-- Keep the fake cache in memory so failures are deterministic.
local files = {}
local original_open, original_rename, original_remove = io.open, os.rename, os.remove
io.open = function(path, mode)
    if mode == "rb" then
        if not files[path] then return nil, "missing" end
        return {read = function() return files[path] end, close = function() return true end}
    end
    if mode == "wb" then
        files[path] = ""
        return {
            write = function(_, content) files[path] = content; return true end,
            close = function() return true end,
        }
    end
end
os.rename = function(from, to)
    if not files[from] or files[to] then return nil, "rename failed" end
    files[to], files[from] = files[from], nil
    return true
end
os.remove = function(path) files[path] = nil; return true end
local fake_open, fake_rename = io.open, os.rename
local function write(path, content)
    local f = assert(io.open(path, "wb")); assert(f:write(content)); assert(f:close())
end
local function cleanup()
    os.remove(cache_path); os.remove(backup)
end
utils.getpid = function() return 12345 end
cleanup()

-- Failed writes must never replace a valid cache with partial data.
write(cache_path, "valid")
io.open = function(path, mode)
    if path == cache_path .. ".tmp.12345" and mode == "wb" then
        return {write = function() return nil, "disk full" end, close = function() return true end}
    end
    return fake_open(path, mode)
end
assert(not api.save_cache(cache_path, {})); io.open = fake_open
assert(api.read_cache_file(cache_path), "failed write destroyed valid cache")

-- Recovery must retain the only good backup if final rename fails.
write(cache_path, "corrupt"); write(backup, "valid")
os.rename = function(from, to)
    if from == cache_path .. ".tmp.12345" then return nil, "rename failed" end
    return fake_rename(from, to)
end
assert(not api.save_cache(cache_path, {})); os.rename = fake_rename
assert(api.read_cache_file(cache_path) or api.read_cache_file(backup), "good recovery copy lost")
cleanup()
write(backup, "valid")
os.rename = function(from, to)
    if from == cache_path .. ".tmp.12345" then return nil, "rename failed" end
    return fake_rename(from, to)
end
assert(not api.save_cache(cache_path, {})); os.rename = fake_rename
assert(api.read_cache_file(cache_path) or api.read_cache_file(backup), "backup lost when primary absent")
cleanup()

assert(api.apply_threads(4, "test")); current_threads = 6
api.restore_override(); assert(current_threads == 6, "user setting overwritten")
assert(api.apply_threads(4, "test")); api.restore_override()
assert(current_threads == 6, "original setting not restored")

assert(not api.pause_state(), "test playback should start unpaused")
api.pause_for_probe()
assert(api.pause_state(), "thread probe did not pause playback")
local pause_calls_after_first_request = pause_set_calls
api.pause_for_probe()
assert(pause_set_calls == pause_calls_after_first_request, "probe pause was applied twice")
api.restore_probe_pause()
assert(not api.pause_state(), "probe pause was not restored")

api.pause_for_probe()
current_pause = false -- simulate the user pressing play during the probe
api.restore_probe_pause()
assert(not api.pause_state(), "user pause change was overwritten")

local state = api.report_state()
state.visible = false
api.update_zero_copy_report("nvjpeg2k-autotune-gpu-ready\nnvjpeg2k: transfer counters: DtoH calls=1 bytes=1, CPU pack calls=0 bytes=0")
assert(state.zero_copy == "not-confirmed" and state.dtoh_calls == 1, "hidden report lost transfer evidence")
api.capture_power_profile_log({text = "unrelated text active (mode 1)"})
assert(api.power_profile().state ~= "active", "unrelated log changed NVAPI status")
local stream, reason = api.parse_stream("no-codec")
assert(not stream and not reason, "incomplete metadata was treated as a definite codec")
stream, reason = api.parse_stream("h264")
assert(not stream and reason == "codec is h264", "non-JPEG 2000 codec was not classified")
io.open, os.rename, os.remove = original_open, original_rename, original_remove
print("jpeg2000 autotune focused regressions: PASS")
