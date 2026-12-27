-- Focused regression tests for the portable autotuner, run with LuaJIT.
local source_path = assert(arg[1])
local cache_path = "test-cache.json"
local current_threads = 7
local current_pause = false
local event_handlers = {}
local periodic_timers = {}
local nvidia_sample_calls = 0
local osd_update_calls = 0
local osd_text_messages = {}
local command_calls = {}
local probe_codec_output = "jpeg2000\n"
local current_properties = {
    hwdec = "d3d11va",
    ["hwdec-current"] = "no",
    ["gpu-api"] = "d3d11",
    ["gpu-context"] = "d3d11",
    vd = "jpeg2000_nvjpeg",
}
local pause_set_calls = 0
local mp = {
    get_property = function(name, default)
        if current_properties[name] ~= nil then return current_properties[name] end
        return default
    end,
    set_property = function(name, value)
        if current_properties[name] == nil then return false, "unknown property" end
        current_properties[name] = value
        return true
    end,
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
    register_event = function(name, callback) event_handlers[name] = callback end,
    add_hook = function() end,
    add_key_binding = function() end,
    osd_message = function(text)
        osd_update_calls = osd_update_calls + 1
        if text and text ~= "" then osd_text_messages[#osd_text_messages + 1] = tostring(text) end
    end,
    get_time = function() return 0 end,
    add_timeout = function() return {kill = function() end} end,
    add_periodic_timer = function(interval, callback)
        local timer = {
            interval = interval,
            callback = callback,
            killed = false,
        }
        function timer:kill() self.killed = true end
        periodic_timers[#periodic_timers + 1] = timer
        return timer
    end,
    command_native = function(request)
        if type(request) == "table" and request._name == "subprocess" then
            local args = request.args or {}
            local function has_arg(fragment)
                for _, value in ipairs(args) do
                    if tostring(value):find(fragment, 1, true) then return true end
                end
                return false
            end
            if has_arg("show_entries") then
                return {status = 0, stdout = probe_codec_output, stderr = ""}
            end
            if has_arg("query-gpu=utilization") then
                nvidia_sample_calls = nvidia_sample_calls + 1
                return {
                    status = 0,
                    stdout = "42, 70.0, 220.0, 1234, 12288, 55\n",
                    stderr = "",
                }
            end
            return {
                status = 0,
                stdout = "",
                stderr = "",
            }
        end
        if type(request) == "table" and request[1] == "expand-path" then
            return request[2]
        end
        return nil
    end,
    command = function(value)
        command_calls[#command_calls + 1] = tostring(value)
    end,
}
local utils = {
    join_path = function(first, second)
        if not first or first == "" then return second end
        return tostring(first) .. "/" .. tostring(second)
    end,
    file_info = function() return {size = 1, mtime = 1} end,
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
    select_jpeg2000_cuda = select_jpeg2000_cuda,
    restore_jpeg2000_cuda_options = restore_jpeg2000_cuda_options,
    select_av1_dav1d = select_av1_dav1d,
    restore_av1_dav1d_options = restore_av1_dav1d_options,
    handle_av1_file_loaded = handle_av1_file_loaded,
    pause_for_probe = pause_for_probe, restore_probe_pause = restore_probe_pause,
    pause_state = pause_state,
    update_zero_copy_report = update_zero_copy_report,
    report_state = function() return report_state end,
    capture_power_profile_log = capture_power_profile_log,
    power_profile = function() return power_profile end,
    parse_stream = parse_stream,
    finish_report = finish_report,
    hide_report = hide_report,
    detect_video_path = detect_video_path,
    start_gpu_monitor = start_gpu_monitor,
    stop_gpu_monitor = stop_gpu_monitor,
    gpu_monitor = function() return gpu_monitor end,
}
]]
local chunk = assert(loadstring(source .. "\n" .. exported, "@" .. source_path))
local api = chunk()
local backup = cache_path .. ".bak"
-- Keep the fake cache in memory so failures are deterministic.
local files = {}
local original_open, original_rename, original_remove = io.open, os.rename, os.remove
io.open = function(path, mode)
    if tostring(path):lower():match("nvidia%-smi%.exe$") and mode == "rb" then
        return {close = function() return true end}
    end
    if tostring(path):lower():match("ffprobe%.exe$") and mode == "rb" then
        return {close = function() return true end}
    end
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

assert(api.select_jpeg2000_cuda(), "JPEG 2000 CUDA selection failed")
assert(current_properties.hwdec == "nvdec", "JPEG 2000 did not select nvdec")
assert(current_properties["gpu-api"] == "d3d11", "JPEG 2000 changed gpu-api")
assert(current_properties["gpu-context"] == "d3d11", "JPEG 2000 changed gpu-context")
api.restore_jpeg2000_cuda_options()
assert(current_properties.hwdec == "d3d11va", "JPEG 2000 hwdec was not restored")

assert(api.select_jpeg2000_cuda(), "JPEG 2000 CUDA selection failed on second run")
current_properties.hwdec = "no" -- simulate an explicit user change
api.restore_jpeg2000_cuda_options()
assert(current_properties.hwdec == "no", "user hwdec change was overwritten")
assert(current_properties["gpu-api"] == "d3d11", "unchanged gpu-api was not restored")
assert(current_properties["gpu-context"] == "d3d11", "unchanged gpu-context was not restored")
current_properties.hwdec = "d3d11va"

-- AV1 starts paused before decoder creation. With an explicitly software
-- hwdec profile, libdav1d is selected before decoder initialization and the
-- first file-loaded event only releases the startup pause.
probe_codec_output = "av1\n"
current_pause = false
current_properties.hwdec = "no"
current_properties["hwdec-current"] = "no"
current_properties.vd = "jpeg2000_nvjpeg"
api.detect_video_path("software-av1.mkv")
assert(api.pause_state(), "AV1 detection did not pause before decoder selection")
assert(current_properties.vd == "libdav1d", "software AV1 was not selected before decoder initialization")
assert(#command_calls == 0, "software AV1 requested a late decoder reload")
api.handle_av1_file_loaded()
assert(not api.pause_state(), "AV1 file-loaded did not restore playback pause state")
api.restore_av1_dav1d_options()
assert(current_properties.vd == "jpeg2000_nvjpeg", "AV1 decoder option was not restored")

-- An active hardware decoder keeps the configured decoder and does not reload.
probe_codec_output = "av1\n"
current_pause = false
current_properties.hwdec = "d3d11va"
current_properties["hwdec-current"] = "d3d11va"
current_properties.vd = "jpeg2000_nvjpeg"
api.detect_video_path("hardware-av1.mkv")
api.handle_av1_file_loaded()
assert(current_properties.vd == "jpeg2000_nvjpeg", "hardware AV1 path was replaced by libdav1d")
assert(not api.pause_state(), "hardware AV1 path left playback paused")

probe_codec_output = "jpeg2000\n"
current_properties["hwdec-current"] = "no"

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

-- JPEG 2000 classification must pause playback immediately, before the
-- asynchronous metadata/probe work begins.
current_pause = false
current_properties.hwdec = "d3d11va"
api.detect_video_path("sample.mkv")
assert(current_properties.hwdec == "nvdec", "JPEG 2000 early detection did not select CUDA")
assert(api.pause_state(), "JPEG 2000 early detection did not pause immediately")
api.restore_probe_pause()
api.restore_jpeg2000_cuda_options()
assert(not api.pause_state(), "early JPEG 2000 pause was not restored")

local osd_messages_before_cache = #osd_text_messages
assert(api.apply_threads(8, "cache"), "cached thread selection failed")
assert(#osd_text_messages == osd_messages_before_cache,
    "cached JPEG 2000 startup displayed the GPU thread OSD message")
api.restore_override()

-- Telemetry runs once per second only while the GUI is visible. Completing a
-- probe hides the GUI and stops the timer; an already queued callback must not
-- take another hardware sample.
state.path = "sample.mkv"
state.stream = {width = 1920, height = 1080, pix_fmt = "gbrp12le", bits = 12}
state.mode = "running"
state.visible = true
state.selected_source = "probe"
state.summary_logged = true
state.telemetry = nil
api.start_gpu_monitor()
local monitor = api.gpu_monitor()
assert(monitor.timer, "telemetry timer was not started while GUI was visible")
assert(monitor.timer.interval == 1.0, "telemetry interval is not one second")
assert(monitor.samples == 1 and nvidia_sample_calls == 1, "initial telemetry sample missing")
assert(state.telemetry == monitor and monitor.current.utilization == 42,
    "GUI report did not receive live telemetry")
local timer = monitor.timer
timer.callback()
assert(monitor.samples == 2 and nvidia_sample_calls == 2,
    "telemetry did not poll on the periodic callback")
assert(osd_update_calls > 0, "telemetry sample did not refresh the GUI report")
state.mode = "complete"
api.finish_report()
assert(not state.visible, "GUI report remained visible after measurements")
assert(timer.killed and monitor.timer == nil, "telemetry timer remained active after measurements")
local samples_after_finish = monitor.samples
timer.callback()
assert(monitor.samples == samples_after_finish and nvidia_sample_calls == 2,
    "hidden GUI continued sampling telemetry")
assert(event_handlers["end-file"], "end-file cleanup handler is missing")
event_handlers["end-file"]()
assert(monitor.timer == nil, "telemetry monitor was not reset at file end")
assert(event_handlers["start-file"], "start-file cleanup handler is missing")
event_handlers["start-file"]()
io.open, os.rename, os.remove = original_open, original_rename, original_remove
print("jpeg2000 autotune focused regressions: PASS")
