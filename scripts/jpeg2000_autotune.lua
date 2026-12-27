-- JPEG 2000 GPU thread autotuner and ProRes Vulkan selector for the MPV AC-4
-- portable build.
--
-- The tuner starts when mpv opens the current file.  Its bundled FFmpeg
-- measurements run in the background so closing mpv never waits for a probe.
-- It measures a short CUDA/null-output decode at a small set of thread counts,
-- then applies the fastest result to mpv's hwdec-threads option.  Results are
-- cached per JPEG 2000 stream profile (resolution, pixel format, bit depth),
-- GPU/driver and decoder toolchain so similar videos reuse the tuned thread
-- count immediately without storing file paths.
-- During a probe it shows an ASS report with progress, zero-copy evidence and
-- sampled NVIDIA utilization/power telemetry. The report closes after the
-- probe and polling resumes only if the user reopens it with F1.
-- For local ProRes files it selects mpv's Vulkan Video decoder before the
-- decoder is created, then restores the configured D3D11 options at file end.
-- JPEG 2000 files select the CUDA decoder before the decoder is created, even
-- when the general profile prefers D3D11VA for ordinary codecs.

local mp = require "mp"
local msg = require "mp.msg"
local utils = require "mp.utils"
local options = require "mp.options"

local CACHE_VERSION = 7
local PROBE_MARKER = "nvjpeg2k-autotune-gpu-ready"

local o = {
    enabled = true,
    fallback_threads = 4,
    probe_frames = 120,
    candidates = "2,4,6,8",
    probe_timeout = 20,
    metadata_timeout = 8,
    probe_budget = 60,
    negative_cache_ttl = 300,
    cache_ttl = 604800,
    probe_repeats = 2,
    selection_margin = 0.03,
    ffmpeg_path = "auto",
    ffprobe_path = "auto",
    show_osd = true,
    prores_vulkan = true,
    av1_dav1d = true,
}
options.read_options(o, "jpeg2000-autotune")

local active_job
local active_hook
local active_hook_deferred = false
local session = 0
local applied_override
local probe_pause_override
local probe_start_timer
local gpu_signature
local gpu_available
local gpu_probe_time
local tool_cache = {}
local tool_cache_time = {}
local stream_cache = {}
local prores_saved_options
local jpeg2000_saved_options
local av1_saved_options
local av1_pause_override
local av1_pending
local report_overlay
local report_hide_timer
local power_profile_log_capture_available = false
local power_profile_timeout
local power_profile = {
    state = "waiting",
    policy = "",
}
local report_state = {
    visible = false,
    mode = "idle",
    path = "",
    stream = nil,
    gpu = "detecting",
    progress_done = 0,
    progress_total = 0,
    probe_started = nil,
    probe_estimate = 4,
    candidate = nil,
    repeat_index = 0,
    repeats = 0,
    frames = 0,
    results = {},
    selected_threads = nil,
    selected_source = nil,
    reason = nil,
    summary_logged = false,
    renderer_status = "waiting",
    renderer_detail = "",
    zero_copy = "checking",
    marker_seen = false,
    dtoh_calls = 0,
    pack_calls = 0,
    telemetry = nil,
}
local gpu_monitor = {
    timer = nil,
    sampling = false,
    active = false,
    available = false,
    samples = 0,
    current = nil,
    peak = nil,
}
local update_report
local telemetry_mode_active
local ensure_gpu_monitor
local stop_gpu_monitor
local hide_report

local function source_directory()
    local source = debug.getinfo(1, "S").source
    if type(source) ~= "string" then
        return nil
    end
    if source:sub(1, 1) == "@" then
        source = source:sub(2)
    end
    return source:match("^(.*)[/\\\\][^/\\\\]+$")
end

local script_directory = source_directory()

local function trim(value)
    if not value then
        return ""
    end
    return (tostring(value):gsub("^%s+", ""):gsub("%s+$", ""))
end

local function is_file(path)
    if not path or path == "" then
        return false
    end
    local file = io.open(path, "rb")
    if not file then
        return false
    end
    file:close()
    return true
end

local function is_directory(path)
    if not path or path == "" then
        return false
    end
    local info = utils.file_info(path)
    return info and info.is_dir == true
end

local function expand_path(value)
    local expanded = mp.command_native({"expand-path", value})
    if type(expanded) == "string" and expanded ~= "" then
        return expanded
    end
    return nil
end

local function join_path(first, second)
    if not first or first == "" then
        return second
    end
    return utils.join_path(first, second)
end

local function resolve_path(value)
    value = trim(value)
    if value == "" or value == "auto" then
        return nil
    end

    local expanded = expand_path(value)
    if expanded and expanded ~= "" then
        if expanded:match("^%a:[/\\]")
            or expanded:sub(1, 1) == "/"
            or expanded:sub(1, 2) == "\\\\" then
            return expanded
        end

        local working_directory = mp.get_property("working-directory", "")
        return join_path(working_directory, expanded)
    end

    local working_directory = mp.get_property("working-directory", "")
    return join_path(working_directory, value)
end

local function configured_path(value)
    local resolved = resolve_path(value)
    if resolved and is_file(resolved) then
        return resolved
    end
    return nil
end

local function find_tool(configured, name)
    local lookup_key = tostring(configured or "") .. "\0" .. name
    local cached = tool_cache[lookup_key]
    if cached ~= nil then
        if cached ~= false then
            return cached
        end

        -- A missing nvidia-smi may be a transient driver or PATH problem.
        -- Keep the negative result for the short retry window, while
        -- allowing a later file to recover GPU tuning in this session.
        local retry_after = name:lower() == "nvidia-smi.exe" and 5 or nil
        local checked_at = tool_cache_time[lookup_key]
        if not retry_after or not checked_at or mp.get_time() - checked_at < retry_after then
            return nil
        end
        tool_cache[lookup_key] = nil
        tool_cache_time[lookup_key] = nil
    end

    local explicit = configured_path(configured)
    if explicit then
        tool_cache[lookup_key] = explicit
        return explicit
    end

    -- Resolve bundled tools from the script location so the portable build
    -- never benchmarks against an unrelated FFmpeg found in the working
    -- directory or PATH.
    if script_directory then
        local candidate = join_path(script_directory, "../" .. name)
        if is_file(candidate) then
            tool_cache[lookup_key] = candidate
            return candidate
        end
    end

    -- nvidia-smi is optional telemetry, not a decoder dependency. NVIDIA's
    -- driver normally installs it under Program Files\NVIDIA Corporation\NVSMI,
    -- which is not necessarily included in PATH.
    if tostring(name):lower() == "nvidia-smi.exe" then
        for _, variable in ipairs({"ProgramW6432", "ProgramFiles", "ProgramFiles(x86)"}) do
            local program_files = os.getenv(variable)
            if program_files and program_files ~= "" then
                local candidate = join_path(program_files, "NVIDIA Corporation/NVSMI/nvidia-smi.exe")
                if is_file(candidate) then
                    tool_cache[lookup_key] = candidate
                    return candidate
                end
            end
        end
    else
        -- FFmpeg and ffprobe are required to be bundled beside the player.
        -- Missing copies disable autotuning instead of silently selecting an
        -- unrelated program from the host system.
        tool_cache[lookup_key] = false
        tool_cache_time[lookup_key] = mp.get_time()
        return nil
    end

    -- Allow nonstandard NVIDIA driver installations where nvidia-smi is on
    -- PATH. Use an absolute System32 where.exe so the current directory cannot
    -- provide a replacement for the Windows lookup tool.
    local system_root = os.getenv("SystemRoot") or os.getenv("WINDIR") or "C:\\Windows"
    local where_exe = join_path(system_root, "System32/where.exe")
    if is_file(where_exe) then
        local result = mp.command_native({
            _name = "subprocess",
            playback_only = false,
            capture_stdout = true,
            capture_stderr = true,
            args = {where_exe, "$PATH:" .. name},
        })
        if result and result.status == 0 and result.stdout then
            for line in tostring(result.stdout):gmatch("[^\r\n]+") do
                line = trim(line)
                if is_file(line) then
                    tool_cache[lookup_key] = line
                    return line
                end
            end
        end
    end

    tool_cache[lookup_key] = false
    tool_cache_time[lookup_key] = mp.get_time()
    return nil
end

local function parse_candidates(value)
    local values = {}
    local seen = {}
    for token in tostring(value or ""):gmatch("[^,%s]+") do
        local number = tonumber(token)
        if number then
            number = math.floor(number)
            if number >= 1 and number <= 16 and not seen[number] then
                values[#values + 1] = number
                seen[number] = true
            end
        end
    end
    if #values == 0 then
        values = {2, 4, 6, 8}
    end
    return values
end

local function frame_count()
    local frames = tonumber(o.probe_frames) or 120
    return math.max(32, math.min(240, math.floor(frames)))
end

local function timeout_seconds()
    local timeout = tonumber(o.probe_timeout) or 20
    return math.max(5, math.min(300, timeout))
end

local function metadata_timeout_seconds()
    local timeout = tonumber(o.metadata_timeout) or 8
    return math.max(5, math.min(60, timeout))
end

local function probe_repeat_count()
    local repeats = tonumber(o.probe_repeats) or 2
    return math.max(1, math.min(3, math.floor(repeats)))
end

local function probe_budget_seconds()
    local budget = tonumber(o.probe_budget) or 60
    return math.max(5, math.min(600, budget))
end

local function negative_cache_ttl_seconds()
    local ttl = tonumber(o.negative_cache_ttl) or 300
    return math.max(0, math.min(86400, math.floor(ttl)))
end

local function cache_ttl_seconds()
    local ttl = tonumber(o.cache_ttl) or 604800
    return math.max(0, math.min(604800, math.floor(ttl)))
end

local function selection_margin_fraction()
    local margin = tonumber(o.selection_margin) or 0.03
    return math.max(0, math.min(0.25, margin))
end

local function run_async(args, timeout, callback)
    local job = {
        done = false,
        started = mp.get_time(),
        timer = nil,
        handle = nil,
    }
    active_job = job

    local function finish(spawned, result, error_string)
        if job.done then
            return
        end
        job.done = true
        if job.timer then
            job.timer:kill()
            job.timer = nil
        end
        if active_job == job then
            active_job = nil
        end
        callback(spawned, result, error_string, mp.get_time() - job.started, false)
    end

    job.handle = mp.command_native_async({
        _name = "subprocess",
        playback_only = false,
        capture_stdout = true,
        capture_stderr = true,
        capture_size = 4 * 1024 * 1024,
        args = args,
    }, function(success, result, error_string)
        if not success then
            finish(false, result, error_string or "subprocess could not start")
        else
            finish(true, result, error_string)
        end
    end)

    if not job.handle then
        finish(false, nil, "subprocess command could not be created")
        return job
    end

    job.timer = mp.add_timeout(timeout, function()
        if job.done then
            return
        end
        job.done = true
        if active_job == job then
            active_job = nil
        end
        if job.handle then
            mp.abort_async_command(job.handle)
        end
        callback(true, nil, "timeout", mp.get_time() - job.started, true)
    end)

    return job
end

local function cancel_active_job()
    if not active_job then
        return
    end
    local job = active_job
    active_job = nil
    if not job.done then
        job.done = true
        if job.timer then
            job.timer:kill()
            job.timer = nil
        end
        if job.handle then
            mp.abort_async_command(job.handle)
        end
    end
end

local function cancel_deferred_load()
    local hook = active_hook
    active_hook = nil
    local was_deferred = active_hook_deferred
    active_hook_deferred = false
    if not hook or not was_deferred then
        return
    end

    local ok, error_message = pcall(function()
        hook:cont()
    end)
    if not ok then
        msg.debug("jpeg2000-autotune: deferred load hook was already closed: " .. tostring(error_message))
    end
end

local function stop_timer(timer)
    if timer then
        timer:kill()
    end
end

local function ass_safe(value)
    local text = tostring(value or "")
    text = text:gsub("\r", " ")
    text = text:gsub("\n", " ")
    text = text:gsub("[{}]", "")
    text = text:gsub("\\", "/")
    return text
end

local function format_metric(value, decimals)
    local number = tonumber(value)
    if not number then
        return "n/a"
    end
    decimals = math.max(0, math.floor(tonumber(decimals) or 0))
    return string.format("%." .. tostring(decimals) .. "f", number)
end

local function utf8_shorten(value, limit)
    local chars = {}
    for char in tostring(value or ""):gmatch("[%z\1-\127\194-\244][\128-\191]*") do
        chars[#chars + 1] = char
    end
    if #chars <= limit then
        return table.concat(chars)
    end
    return table.concat(chars, "", 1, limit - 3) .. "..."
end

local function report_file_name(path)
    local name = tostring(path or "")
    name = name:gsub("[/\\]+$", "")
    name = name:match("([^/\\]+)$") or name
    return utf8_shorten(name, 64)
end

local function report_short_text(value, limit)
    local text = tostring(value or ""):gsub("%s+", " ")
    return utf8_shorten(text, limit)
end

local function report_stream_text(stream)
    if not stream then
        return "detecting stream"
    end
    local dimensions = tostring(stream.width or "?") .. "x" .. tostring(stream.height or "?")
    local pixel_format = tostring(stream.pix_fmt or "unknown")
    local bits = stream.bits_per_raw_sample and (" / " .. tostring(stream.bits_per_raw_sample) .. " bit") or ""
    return dimensions .. " / " .. pixel_format .. bits
end

local function report_status_text()
    local mode = report_state.mode
    if mode == "preparing" then
        return "PREPARING CUDA PROBE"
    elseif mode == "running" then
        return "RUNNING GPU MEASUREMENTS"
    elseif mode == "complete" then
        return "COMPLETE"
    elseif mode == "partial" then
        return "PARTIAL RESULT"
    elseif mode == "cached" then
        return "CACHE HIT"
    elseif mode == "fallback" then
        return "FALLBACK APPLIED"
    elseif mode == "skipped" then
        return "SKIPPED"
    elseif mode == "error" then
        return "PROBE FAILED"
    end
    return "IDLE"
end

local function report_progress_percent()
    if report_state.progress_total <= 0 then
        return 0
    end
    local completed = report_state.progress_done
    if report_state.candidate and report_state.probe_started then
        local estimate = math.max(1, tonumber(report_state.probe_estimate) or 4)
        local elapsed = math.max(0, mp.get_time() - report_state.probe_started)
        completed = completed + math.min(0.9, elapsed / estimate)
    end
    local value = completed / report_state.progress_total * 100
    return math.max(0, math.min(100, math.floor(value + 0.5)))
end

local function report_progress_bar(percent, width)
    local filled = math.floor((percent / 100) * width + 0.5)
    filled = math.max(0, math.min(width, filled))
    return "[" .. string.rep("#", filled) .. string.rep("-", width - filled) .. "]"
end

local function report_probe_transfer_text()
    if report_state.zero_copy == "confirmed" then
        return "no DtoH / CPU pack transfers reported"
    elseif report_state.zero_copy == "cached-confirmed" then
        return "cached: no transfers reported"
    elseif report_state.zero_copy == "cached-not-confirmed" then
        return "cached; previous probe saw transfers"
    elseif report_state.zero_copy == "not-confirmed" then
        return "DtoH " .. tostring(report_state.dtoh_calls)
            .. " / CPU pack " .. tostring(report_state.pack_calls)
    elseif report_state.zero_copy == "cached-unknown" then
        return "cached; counters unknown"
    elseif report_state.zero_copy == "not-applicable" then
        return "not tested (CUDA probe skipped)"
    elseif report_state.zero_copy == "unknown" then
        return "probe did not complete"
    end
    return "checking transfer counters"
end

local function report_renderer_text()
    if report_state.renderer_status == "active" then
        return report_state.renderer_detail
    elseif report_state.renderer_status == "software" then
        return "software frame at the renderer"
    elseif report_state.renderer_status == "hardware" then
        return report_state.renderer_detail
    elseif report_state.renderer_status == "unavailable" then
        return "GPU renderer is unavailable"
    elseif report_state.renderer_status == "unverified" then
        return "CUDA renderer path could not be confirmed"
    end
    return "waiting for mpv to present a frame"
end

local function reset_power_profile_status()
    stop_timer(power_profile_timeout)
    power_profile_timeout = nil
    local policy = mp.get_property("options/nvapi-power", "")
    local state = power_profile_log_capture_available and "waiting" or "unavailable"
    if policy == "off" or policy == "-1" then
        state = "unmanaged"
    elseif policy == "" then
        state = "unavailable"
    end
    power_profile = {
        state = state,
        policy = policy,
    }
end

local function report_power_profile_text()
    if power_profile.state == "active" then
        return "High Performance active (mode 1)"
    elseif power_profile.state == "adaptive" then
        return "Adaptive active (mode 0; max mode off)"
    elseif power_profile.state == "applying-max" then
        return "High Performance saved; waiting for restart"
    elseif power_profile.state == "applying-adaptive" then
        return "Adaptive saved; waiting for restart"
    elseif power_profile.state == "unmanaged" then
        return "mpv control off; driver mode unverified"
    elseif power_profile.state == "failed" then
        return "NVAPI update failed; mode unverified"
    elseif power_profile.state == "unavailable" then
        return "NVAPI status feed unavailable"
    elseif power_profile.state == "unconfirmed" then
        return "no NVAPI readback received"
    end
    return "waiting for NVAPI readback (" .. (power_profile.policy ~= "" and power_profile.policy or "unknown") .. ")"
end

local function report_gpu_text()
    local telemetry = report_state.telemetry
    local peak = telemetry and telemetry.peak
    local current = telemetry and telemetry.current
    if not peak or telemetry.samples == 0 then
        if report_state.mode == "cached" then
            return "not sampled (cache hit)"
        end
        return "telemetry unavailable"
    end

    local parts = {}
    if peak.utilization then
        local level = "LOW"
        if peak.utilization >= 95 then
            level = "near max"
        elseif peak.utilization >= 80 then
            level = "MEDIUM"
        end
        local now = current and current.utilization and (format_metric(current.utilization, 0) .. "% now / ") or ""
        parts[#parts + 1] = "GPU " .. report_progress_bar(peak.utilization, 10) .. " " .. now
            .. format_metric(peak.utilization, 0) .. "% peak (" .. level .. ")"
    end
    if peak.power then
        local current_power = current and current.power
            and (format_metric(current.power, 1) .. " W now / ") or ""
        if peak.power_limit then
            local ratio = peak.power / peak.power_limit * 100
            parts[#parts + 1] = "Power " .. report_progress_bar(ratio, 10) .. " " .. current_power
                .. format_metric(peak.power, 1) .. "/" .. format_metric(peak.power_limit, 1)
                .. " W peak (" .. format_metric(ratio, 0) .. "% cap)"
        else
            parts[#parts + 1] = "Power " .. current_power .. format_metric(peak.power, 1) .. " W peak"
        end
    end
    if peak.temperature then
        local now = current and current.temperature and format_metric(current.temperature, 0) or "n/a"
        parts[#parts + 1] = "Temp " .. now .. "/" .. format_metric(peak.temperature, 0) .. " C (now/peak)"
    end
    if peak.memory_used then
        local total = peak.memory_total and format_metric(peak.memory_total, 0) or "?"
        local now = current and current.memory_used and format_metric(current.memory_used, 0) or "n/a"
        parts[#parts + 1] = "VRAM " .. now .. "/" .. total .. " MiB now / peak "
            .. format_metric(peak.memory_used, 0) .. " MiB"
    end
    if #parts == 0 then
        return "telemetry unavailable"
    end
    return table.concat(parts, " | ")
end

local function report_results_text()
    if not report_state.results or #report_state.results == 0 then
        return "waiting for first completed sample"
    end
    local values = {}
    for _, item in ipairs(report_state.results) do
        values[#values + 1] = tostring(item.threads) .. "T " .. format_metric(item.fps, 2) .. " FPS"
    end
    return table.concat(values, " | ")
end

local function report_intro_lines()
    if report_state.mode == "preparing" or report_state.mode == "running" then
        return {
            "For best JPEG 2000 performance, the decoder is measuring",
            "thread counts to find the best result. Please wait a moment.",
        }
    end
    return {}
end

local function report_plain_lines()
    local percent = report_progress_percent()
    local progress_mark = report_state.candidate and "~" or ""
    local current_test = "-"
    if report_state.candidate then
        current_test = tostring(report_state.candidate) .. " threads / sample "
            .. tostring(report_state.repeat_index) .. "/" .. tostring(report_state.repeats)
    end
    local selected = report_state.selected_threads and (tostring(report_state.selected_threads) .. " threads") or "-"
    if report_state.selected_source then
        selected = selected .. " (" .. tostring(report_state.selected_source) .. ")"
    end
    local reason = report_state.reason and (" / " .. tostring(report_state.reason)) or ""
    local gpu = report_state.gpu ~= "" and report_state.gpu or "detecting"
    local lines = {
        "JPEG 2000  /  GPU AUTOTUNER",
    }
    for _, line in ipairs(report_intro_lines()) do
        lines[#lines + 1] = line
    end
    lines[#lines + 1] = "FILE      " .. report_file_name(report_state.path)
    lines[#lines + 1] = "STREAM    " .. report_stream_text(report_state.stream)
    lines[#lines + 1] = "STATUS    " .. report_status_text() .. report_short_text(reason, 88)
    lines[#lines + 1] = "PROGRESS  " .. report_progress_bar(percent, 24) .. " " .. progress_mark .. tostring(percent) .. "%"
    lines[#lines + 1] = "TEST      " .. current_test .. " / " .. tostring(report_state.frames) .. " frames"
    lines[#lines + 1] = "GPU       " .. report_short_text(gpu, 76)
    lines[#lines + 1] = "TELEMETRY " .. report_gpu_text()
    lines[#lines + 1] = "PROBE     " .. report_probe_transfer_text()
    lines[#lines + 1] = "ZERO-COPY " .. report_renderer_text()
    lines[#lines + 1] = "RESULTS   " .. report_results_text()
    lines[#lines + 1] = "SELECTED  " .. selected
    lines[#lines + 1] = ""
    lines[#lines + 1] = "Press F1 to show or hide this panel"
    return lines
end

-- On-screen panel style. ASS colours are written as BGR.
local STYLE = {
    font = "Segoe UI",
    margin = 16,
    width = 520,
    padding = 16,
    label_width = 112,
    row = 21,
    size = 16,
    title_size = 18,
    background = "&H141210&",
    background_alpha = "&H26&",
    line = "&H45403C&",
    label = "&H9C948C&",
    value = "&HE8E4E0&",
    accent = "&HC8A078&",
    ok = "&H8CBE8C&",
    warn = "&H5AAAD7&",
    error = "&H6464D2&",
}

local function telemetry_rows()
    local telemetry = report_state.telemetry
    local peak = telemetry and telemetry.peak
    local current = telemetry and telemetry.current or {}
    if not peak or telemetry.samples == 0 then
        return {{"Telemetry", report_gpu_text()}}
    end

    local function pair(key, decimals, unit)
        return format_metric(current[key], decimals) .. unit .. "   (peak "
            .. format_metric(peak[key], decimals) .. unit .. ")"
    end

    local rows = {}
    if peak.utilization then
        rows[#rows + 1] = {"Load", pair("utilization", 0, "%")}
    end
    if peak.power then
        local text = pair("power", 1, " W")
        if peak.power_limit then
            text = text .. "   limit " .. format_metric(peak.power_limit, 0) .. " W"
        end
        rows[#rows + 1] = {"Power", text}
    end
    if peak.temperature then
        rows[#rows + 1] = {"Temperature", pair("temperature", 0, " °C")}
    end
    if peak.memory_used then
        local text = pair("memory_used", 0, " MiB")
        if peak.memory_total then
            text = text .. "   of " .. format_metric(peak.memory_total, 0)
        end
        rows[#rows + 1] = {"VRAM", text}
    end
    return rows
end

local function render_report()
    -- Virtual canvas: 720 units high, same aspect ratio as the window.
    local osd_width, osd_height = mp.get_osd_size()
    local aspect = 16 / 9
    if osd_width and osd_height and osd_width > 0 and osd_height > 0 then
        aspect = osd_width / osd_height
    end
    local res_y = 720
    local res_x = math.floor(res_y * aspect + 0.5)
    local min_x = STYLE.width + 2 * STYLE.margin
    if res_x < min_x then
        res_x = min_x
        res_y = math.floor(res_x / aspect + 0.5)
    end

    local left = STYLE.margin + STYLE.padding
    local right = STYLE.margin + STYLE.width - STYLE.padding
    local y = STYLE.margin + 12
    local events = {}

    local function box(x, top, w, h, color, alpha)
        events[#events + 1] = string.format(
            "{\\an7\\pos(%d,%d)\\bord0\\shad0\\1c%s\\1a%s\\p1}m 0 0 l %d 0 %d %d 0 %d{\\p0}",
            x, top, color, alpha or "&H00&", w, w, h, h)
    end

    local function text(x, top, value, color, size, bold, align)
        events[#events + 1] = string.format(
            "{\\an%d\\pos(%d,%d)\\clip(%d,0,%d,%d)\\fn%s\\fs%d\\b%d\\bord0\\shad0\\q2\\1c%s}%s",
            align or 7, x, top, STYLE.margin, STYLE.margin + STYLE.width - 8, res_y,
            STYLE.font, size or STYLE.size, bold and 1 or 0, color or STYLE.value, ass_safe(value))
    end

    local function row(label, value, color, bold)
        text(left, y, label, STYLE.label)
        text(left + STYLE.label_width, y, value, color, nil, bold)
        y = y + STYLE.row
    end

    local function separator()
        y = y + 5
        box(left, y, right - left, 1, STYLE.line)
        y = y + 8
    end

    local mode = report_state.mode
    local status_color = STYLE.value
    if mode == "complete" or mode == "cached" then
        status_color = STYLE.ok
    elseif mode == "partial" or mode == "fallback" then
        status_color = STYLE.warn
    elseif mode == "error" then
        status_color = STYLE.error
    end

    -- Header
    text(left, y, "JPEG 2000  |  GPU AUTOTUNER", STYLE.value, STYLE.title_size, true)
    text(right, y + 2, report_status_text(), status_color, 14, true, 9)
    y = y + 24

    local intro_lines = report_intro_lines()
    for _, line in ipairs(intro_lines) do
        text(left, y, line, STYLE.ok, 16, true)
        y = y + 18
    end
    if #intro_lines > 0 then
        y = y + 3
    end

    local percent = report_progress_percent()
    local bar_width = right - left
    box(left, y, bar_width, 3, STYLE.line)
    local filled = math.floor(bar_width * percent / 100 + 0.5)
    if filled > 0 then
        box(left, y, filled, 3, STYLE.accent)
    end
    y = y + 12

    -- Source
    row("File", report_short_text(report_file_name(report_state.path), 48))
    row("Stream", report_stream_text(report_state.stream))
    local gpu = report_state.gpu ~= "" and report_state.gpu or "detecting"
    row("GPU", report_short_text(gpu, 52))
    local power_profile_color = STYLE.warn
    if power_profile.state == "active" then
        power_profile_color = STYLE.ok
    elseif power_profile.state == "adaptive" or power_profile.state == "unmanaged" then
        power_profile_color = STYLE.value
    elseif power_profile.state == "applying-max" or power_profile.state == "applying-adaptive" then
        power_profile_color = STYLE.accent
    elseif power_profile.state == "failed" then
        power_profile_color = STYLE.error
    end
    row("Power profile", report_short_text(report_power_profile_text(), 52), power_profile_color)
    local progress = tostring(percent) .. "%"
    if report_state.candidate then
        progress = progress .. "   |   " .. tostring(report_state.candidate) .. " threads, sample "
            .. tostring(report_state.repeat_index) .. "/" .. tostring(report_state.repeats)
            .. ", " .. tostring(report_state.frames) .. " frames"
    end
    row("Progress", progress)
    if report_state.reason then
        row("Reason", report_short_text(report_state.reason, 52), status_color)
    end

    separator()
    for _, item in ipairs(telemetry_rows()) do
        row(item[1], item[2])
    end

    separator()
    local results = report_state.results or {}
    if #results == 0 then
        row("Results", "-")
    end
    for index, item in ipairs(results) do
        local chosen = item.threads == report_state.selected_threads
        row(index == 1 and "Results" or "",
            tostring(item.threads) .. " threads:  " .. format_metric(item.fps, 2) .. " FPS",
            chosen and STYLE.accent or STYLE.value, chosen)
    end

    local probe_transfer_color = STYLE.warn
    if report_state.zero_copy == "confirmed" or report_state.zero_copy == "cached-confirmed" then
        probe_transfer_color = STYLE.ok
    elseif report_state.zero_copy == "checking" then
        probe_transfer_color = STYLE.value
    end
    row("Probe transfers", report_short_text(report_probe_transfer_text(), 52), probe_transfer_color)

    local renderer_color = STYLE.warn
    if report_state.renderer_status == "active" then
        renderer_color = STYLE.ok
    elseif report_state.renderer_status == "software" then
        renderer_color = STYLE.error
    elseif report_state.renderer_status == "waiting" then
        renderer_color = STYLE.value
    end
    row("Zero-copy", report_short_text(report_renderer_text(), 52), renderer_color)

    local selected = "-"
    if report_state.selected_threads then
        selected = tostring(report_state.selected_threads) .. " threads"
        if report_state.selected_source then
            selected = selected .. " (" .. tostring(report_state.selected_source) .. ")"
        end
    end
    row("Selected", selected, STYLE.accent, true)

    separator()
    text(left, y, "Press F1 to show or hide this panel", STYLE.accent, 13, true)
    y = y + 20

    -- The background is inserted first so it is drawn under the text.
    local height = y + 8 - STYLE.margin
    local content = events
    events = {}
    box(STYLE.margin, STYLE.margin, STYLE.width, height, STYLE.background, STYLE.background_alpha)
    box(STYLE.margin, STYLE.margin, 3, height, STYLE.accent)
    for _, event in ipairs(content) do
        events[#events + 1] = event
    end

    return table.concat(events, "\n"), res_x, res_y
end

local function ensure_report_overlay()
    if report_overlay then
        return report_overlay
    end
    if type(mp.create_osd_overlay) ~= "function" then
        return nil
    end
    local ok, overlay = pcall(mp.create_osd_overlay, "ass-events")
    if ok and overlay then
        report_overlay = overlay
        return report_overlay
    end
    return nil
end

update_report = function()
    if not o.show_osd or not report_state.visible then
        return
    end
    local overlay = ensure_report_overlay()
    if overlay then
        overlay.data, overlay.res_x, overlay.res_y = render_report()
        overlay:update()
    else
        mp.osd_message(table.concat(report_plain_lines(), "\n"), 5)
    end
end

local function capture_power_profile_log(event)
    local text = tostring(event.text or "")
    if not text:find("NVAPI power profile", 1, true)
        and not text:find("NVAPI restart request failed", 1, true) then
        return
    end
    if text:find("NVAPI restart request failed", 1, true)
        or (text:find("NVAPI power profile", 1, true)
            and (text:find("failed", 1, true) or text:find("unavailable", 1, true))) then
        power_profile.state = "failed"
    else
        local mode = tonumber(text:match("%(mode%s+([%-%d]+)%)"))
        if mode == 1 then
            power_profile.state = text:find("active", 1, true) and "active" or "applying-max"
        elseif mode == 0 then
            power_profile.state = text:find("active", 1, true) and "adaptive" or "applying-adaptive"
        else
            return
        end
    end
    stop_timer(power_profile_timeout)
    power_profile_timeout = nil
    update_report()
end

if type(mp.enable_messages) == "function" then
    local ok = pcall(function()
        mp.enable_messages("info")
        mp.register_event("log-message", capture_power_profile_log)
    end)
    power_profile_log_capture_available = ok
end
reset_power_profile_status()

hide_report = function()
    stop_timer(report_hide_timer)
    report_hide_timer = nil
    report_state.visible = false
    if stop_gpu_monitor then
        stop_gpu_monitor(false)
    end
    if report_overlay then
        report_overlay.data = ""
        report_overlay:update()
    else
        mp.osd_message("", 0)
    end
end

local function finish_report()
    -- Keep the last sample in the report for an optional F1 review, but hide
    -- the GUI and stop all further hardware polling when the probe finishes.
    if report_state.telemetry == nil or report_state.telemetry == gpu_monitor then
        report_state.telemetry = gpu_monitor
    end
    if not report_state.summary_logged then
        report_state.summary_logged = true
        msg.info("jpeg2000-autotune: report status=" .. report_status_text()
            .. "; selected=" .. tostring(report_state.selected_threads or "n/a")
            .. "; FFmpeg-probe-transfers=" .. report_probe_transfer_text()
            .. "; live-renderer-path=" .. report_renderer_text()
            .. "; telemetry=" .. report_gpu_text())
    end
    hide_report()
end

mp.add_key_binding("F1", "jpeg2000-autotune-toggle-report", function()
    if report_state.visible then
        hide_report()
    elseif report_state.path ~= "" and report_state.mode ~= "idle" then
        report_state.visible = true
        if telemetry_mode_active and telemetry_mode_active() then
            ensure_gpu_monitor()
        end
        update_report()
    end
end)

local function clear_report_state()
    report_state.visible = false
    report_state.mode = "idle"
    report_state.path = ""
    report_state.stream = nil
    report_state.progress_done = 0
    report_state.progress_total = 0
    report_state.results = {}
    report_state.selected_threads = nil
    report_state.selected_source = nil
    report_state.reason = nil
    report_state.summary_logged = false
    report_state.telemetry = nil
end

local function begin_report(path, stream)
    hide_report()
    report_state = {
        visible = false,
        mode = "preparing",
        path = path,
        stream = stream,
        gpu = gpu_signature or "detecting",
        progress_done = 0,
        progress_total = 0,
        probe_started = nil,
        probe_estimate = 4,
        candidate = nil,
        repeat_index = 0,
        repeats = 0,
        frames = 0,
        results = {},
        selected_threads = nil,
        selected_source = nil,
        reason = nil,
        summary_logged = false,
        renderer_status = "waiting",
        renderer_detail = "",
        zero_copy = "checking",
        marker_seen = false,
        dtoh_calls = 0,
        pack_calls = 0,
        telemetry = gpu_monitor,
    }
    update_report()
end

local function report_skip(reason)
    if not report_state.visible then
        return
    end
    report_state.mode = "skipped"
    report_state.reason = reason
    report_state.zero_copy = "not-applicable"
    report_state.progress_total = 1
    report_state.progress_done = 1
    finish_report()
end

local function parse_gpu_telemetry(stdout)
    local line = tostring(stdout or ""):match("[^\r\n]+")
    if not line then
        return nil
    end
    local fields = {}
    for value in line:gmatch("[^,]+") do
        fields[#fields + 1] = trim(value)
    end
    if #fields < 6 then
        return nil
    end
    return {
        utilization = tonumber(fields[1]),
        power = tonumber(fields[2]),
        power_limit = tonumber(fields[3]),
        memory_used = tonumber(fields[4]),
        memory_total = tonumber(fields[5]),
        temperature = tonumber(fields[6]),
    }
end

local function sample_gpu_telemetry()
    if gpu_monitor.sampling or not report_state.visible then
        return false
    end

    local smi = find_tool("auto", "nvidia-smi.exe")
    if not smi then
        return false
    end
    gpu_monitor.sampling = true
    local ok, result = pcall(mp.command_native, {
        _name = "subprocess",
        playback_only = false,
        capture_stdout = true,
        capture_stderr = true,
        args = {
            smi,
            "--id=0",
            "--query-gpu=utilization.gpu,power.draw,power.limit,memory.used,memory.total,temperature.gpu",
            "--format=csv,noheader,nounits",
        },
    })
    gpu_monitor.sampling = false
    if not ok or not result or result.status ~= 0 then
        return false
    end
    local sample = parse_gpu_telemetry(result.stdout)
    if not sample then
        return false
    end
    gpu_monitor.available = true
    gpu_monitor.samples = gpu_monitor.samples + 1
    gpu_monitor.current = sample
    gpu_monitor.peak = gpu_monitor.peak or {}
    for _, key in ipairs({"utilization", "power", "power_limit", "memory_used", "memory_total", "temperature"}) do
        if sample[key] and (not gpu_monitor.peak[key] or sample[key] > gpu_monitor.peak[key]) then
            gpu_monitor.peak[key] = sample[key]
        end
    end
    report_state.telemetry = gpu_monitor
    update_report()
    return true
end

local function reset_gpu_monitor()
    stop_timer(gpu_monitor.timer)
    gpu_monitor.timer = nil
    gpu_monitor.sampling = false
    gpu_monitor.active = false
    gpu_monitor.available = false
    gpu_monitor.samples = 0
    gpu_monitor.current = nil
    gpu_monitor.peak = nil
end

telemetry_mode_active = function()
    return report_state.path ~= ""
        and (report_state.mode == "running"
            or report_state.mode == "complete"
            or report_state.mode == "partial"
            or report_state.mode == "fallback"
            or report_state.mode == "cached")
end

ensure_gpu_monitor = function()
    if not o.show_osd or not report_state.visible or gpu_monitor.timer then
        return
    end

    gpu_monitor.active = true
    report_state.telemetry = gpu_monitor
    sample_gpu_telemetry()
    gpu_monitor.timer = mp.add_periodic_timer(1.0, function()
        if gpu_monitor.active and telemetry_mode_active() then
            sample_gpu_telemetry()
        end
    end)
end

local function start_gpu_monitor()
    reset_gpu_monitor()
    ensure_gpu_monitor()
end

stop_gpu_monitor = function(sample_final)
    if sample_final and gpu_monitor.timer and not gpu_monitor.sampling then
        sample_gpu_telemetry()
    end
    stop_timer(gpu_monitor.timer)
    gpu_monitor.timer = nil
    gpu_monitor.active = false
end

local function restore_override()
    if not applied_override then
        return
    end
    local old_value = applied_override.previous
    local applied_override_value = applied_override.value
    applied_override = nil
    -- Preserve an explicit change made while this file was playing.
    if old_value and mp.get_property_number("hwdec-threads") == applied_override_value then
        local ok, error_string = mp.set_property_number("hwdec-threads", old_value)
        if not ok then
            msg.warn("jpeg2000-autotune: could not restore hwdec-threads: " .. tostring(error_string))
        end
    end
end

local function pause_state()
    if mp.get_property_bool then
        local ok, value = pcall(mp.get_property_bool, "pause", false)
        if ok then
            return value == true
        end
    end

    local ok, value = pcall(mp.get_property_native, "pause")
    return ok and value == true
end

local function set_pause_state(value)
    local ok, error_string
    if mp.set_property_bool then
        ok, error_string = mp.set_property_bool("pause", value == true)
    else
        ok, error_string = mp.set_property_native("pause", value == true)
    end
    if ok then
        return true
    end

    -- Keep a command fallback for older mpv Lua bindings that expose the
    -- property setter without its boolean convenience wrapper.
    if mp.commandv then
        local command_ok, command_error = pcall(mp.commandv, "set", "pause", value and "yes" or "no")
        if command_ok then
            return true
        end
        error_string = command_error or error_string
    end
    return false, error_string
end

local function pause_for_probe()
    if probe_pause_override then
        return
    end

    local current = pause_state()
    if current then
        return
    end

    local ok, error_string = set_pause_state(true)
    if not ok then
        msg.warn("jpeg2000-autotune: could not pause playback during thread probe: "
            .. tostring(error_string))
        return
    end
    probe_pause_override = {previous = current, value = true}

    if not pause_state() then
        msg.warn("jpeg2000-autotune: pause request was not confirmed before thread probe")
    end
end

local function restore_probe_pause()
    local override = probe_pause_override
    if not override then
        return
    end
    probe_pause_override = nil

    -- Preserve an explicit pause change made while the probe was running.
    local current = pause_state()
    if current ~= override.value then
        msg.verbose("jpeg2000-autotune: keeping user pause change after thread probe")
        return
    end
    local ok, error_string = set_pause_state(override.previous)
    if not ok then
        msg.warn("jpeg2000-autotune: could not restore playback pause state: "
            .. tostring(error_string))
    end
end

local function apply_threads(value, source)
    value = math.floor(tonumber(value) or tonumber(o.fallback_threads) or 4)
    value = math.max(1, math.min(16, value))

    local current = mp.get_property_number("hwdec-threads", tonumber(o.fallback_threads) or 4)
    local ok, error_string = mp.set_property_number("hwdec-threads", value)
    if not ok then
        msg.warn("jpeg2000-autotune: could not set hwdec-threads=" .. value .. ": " .. tostring(error_string))
        return false
    end

    if not applied_override then
        applied_override = {previous = current, value = value}
    else
        applied_override.value = value
    end

    report_state.selected_threads = value
    report_state.selected_source = source
    update_report()

    msg.info("jpeg2000-autotune: using " .. value .. " GPU decoder threads (" .. source .. ")")
    if o.show_osd and source ~= "cache" then
        if not report_state.visible then
            mp.osd_message("JPEG 2000 GPU threads: " .. value .. " (" .. source .. ")", 2)
        end
    end
    return true
end

local function file_token(path)
    local info = utils.file_info(path)
    if not info then
        return ""
    end
    return tostring(info.size or "") .. ":" .. tostring(info.mtime or "")
end

local function get_gpu_signature()
    local now = mp.get_time()
    if gpu_signature and (gpu_available or not gpu_probe_time
        or now - gpu_probe_time < 5) then
        return gpu_signature
    end

    local smi = find_tool("auto", "nvidia-smi.exe")
    if smi then
        local result = mp.command_native({
            _name = "subprocess",
            playback_only = false,
            capture_stdout = true,
            capture_stderr = true,
            args = {
                smi,
                "--query-gpu=name,driver_version",
                "--format=csv,noheader,nounits",
            },
        })
        if result and result.status == 0 and result.stdout then
            local value = (trim(result.stdout):gsub("\r?\n", ";"))
            if value ~= "" then
                gpu_signature = value
                gpu_available = true
                gpu_probe_time = now
                return gpu_signature
            end
        end
    end

    gpu_available = false
    gpu_signature = "unknown-gpu|hwdec=" .. mp.get_property("hwdec-current", "")
    gpu_probe_time = now
    return gpu_signature
end

local function has_nvidia_gpu()
    if gpu_available == true then
        return true
    end
    if gpu_available == false and gpu_probe_time
        and mp.get_time() - gpu_probe_time < 5 then
        return gpu_available
    end
    get_gpu_signature()
    return gpu_available == true
end

local function cache_path()
    -- Keep the cache with this portable player, independent of mpv's active
    -- user config directory or the process working directory.
    local player_directory
    if script_directory then
        player_directory = script_directory:match("^(.*)[/\\\\][^/\\\\]+$")
    end
    if not player_directory or player_directory == "" then
        player_directory = expand_path("~~exe_dir/")
    end
    if not player_directory or player_directory == "" then
        player_directory = mp.get_property("working-directory", "")
    end

    local cache_directory = join_path(player_directory, "mpv")
    return join_path(cache_directory, "jpeg2000-thread-cache.json")
end

local function read_cache_file(path)
    local file = io.open(path, "rb")
    if not file then
        return nil
    end
    local raw = file:read("*a")
    file:close()
    local parsed = utils.parse_json(raw or "")
    if type(parsed) ~= "table" or parsed.version ~= CACHE_VERSION
        or type(parsed.entries) ~= "table" then
        return nil
    end
    return parsed
end

local function load_cache(path)
    local parsed = read_cache_file(path)
    if parsed then
        return parsed
    end

    local backup = path .. ".bak"
    parsed = read_cache_file(backup)
    if parsed then
        msg.warn("jpeg2000-autotune: recovering cache from " .. backup)
        return parsed
    end

    if is_file(path) or is_file(backup) then
        msg.warn("jpeg2000-autotune: ignoring invalid cache " .. path)
    end
    return {version = CACHE_VERSION, entries = {}}
end

local function save_cache(path, data)
    local encoded = utils.format_json(data, true)
    if not encoded then
        return false
    end

    local temporary = path .. ".tmp." .. tostring(utils.getpid())
    local file = io.open(temporary, "wb")
    if not file then
        msg.warn("jpeg2000-autotune: could not write temporary cache " .. temporary)
        return false
    end
    local written = file:write(encoded)
    local closed = file:close()
    if not written or not closed then
        os.remove(temporary)
        msg.warn("jpeg2000-autotune: could not finish writing temporary cache " .. temporary)
        return false
    end

    -- Windows rename does not replace an existing file. Keep a backup while
    -- replacing the cache and restore it if the final rename fails.
    local backup = path .. ".bak"
    if is_file(path) then
        if read_cache_file(backup) and not read_cache_file(path) then
            -- The main file is corrupt and the backup is the only good copy.
            if not os.remove(path) then
                os.remove(temporary)
                return false
            end
        else
            os.remove(backup)
            if not os.rename(path, backup) then
                os.remove(temporary)
                msg.warn("jpeg2000-autotune: could not back up cache " .. path)
                return false
            end
        end
    end
    local ok = os.rename(temporary, path)
    if ok then
        os.remove(backup)
        return true
    end
    if is_file(backup) then
        os.rename(backup, path)
    end
    os.remove(temporary)
    msg.warn("jpeg2000-autotune: could not replace cache " .. path)
    return false
end

local function toolchain_token(ffmpeg, ffprobe)
    local directory = utils.split_path(ffmpeg)
    local parts = {
        file_token(ffmpeg),
        file_token(ffprobe),
    }

    local names = utils.readdir(directory, "files") or {}
    table.sort(names)
    local dll_count = 0
    for _, name in ipairs(names) do
        local lower = tostring(name):lower()
        if lower:match("^avcodec%-%d+%.dll$")
            or lower:match("^avformat%-%d+%.dll$")
            or lower:match("^avutil%-%d+%.dll$")
            or lower:match("^sw[a-z]+%-%d+%.dll$")
            or lower:match("^nvjpeg2k.*%.dll$") then
            dll_count = dll_count + 1
            parts[#parts + 1] = lower .. "=" .. file_token(join_path(directory, name))
        end
    end
    if dll_count == 0 then
        parts[#parts + 1] = "decoder-dlls=none"
    end
    return table.concat(parts, ",")
end

local function stream_profile_token(stream)
    local pix_fmt = tostring(stream.pix_fmt or "unknown")
    local bits = tostring(stream.bits_per_raw_sample or "")
    return tostring(stream.width or "") .. "x" .. tostring(stream.height or "")
        .. ":" .. pix_fmt .. ":" .. bits
end

local function cache_key(stream, ffmpeg, ffprobe)
    local version = mp.get_property("mpv-version", "unknown")
    local decoder_info = toolchain_token(ffmpeg, ffprobe)
    local candidates = table.concat(parse_candidates(o.candidates), ",")
    return table.concat({
        "v" .. CACHE_VERSION,
        get_gpu_signature(),
        version,
        decoder_info,
        stream_profile_token(stream),
        "probe=" .. frame_count() .. ":" .. candidates .. ":"
            .. probe_repeat_count() .. ":" .. selection_margin_fraction(),
    }, "|")
end

local function cache_lookup(data, key)
    for _, entry in ipairs(data.entries or {}) do
        if entry.key == key and tonumber(entry.threads) then
            local valid = false
            if not entry.failed then
                local updated = tonumber(entry.updated_unix)
                local ttl = cache_ttl_seconds()
                local age = updated and os.time() - updated or nil
                if age and age < 0 then
                    age = 0
                end
                if ttl == 0 or (age and age <= ttl) then
                    valid = true
                else
                    msg.debug("jpeg2000-autotune: expiring positive cache entry")
                end
            else
                local updated = tonumber(entry.updated_unix)
                local ttl = negative_cache_ttl_seconds()
                local age = updated and os.time() - updated or nil
                if age and age < 0 then
                    age = 0
                end
                if updated and ttl > 0 and age <= ttl then
                    valid = true
                end
            end
            if valid then
                return entry
            end
        end
    end
    return nil
end

local function cache_store(data, key, threads, fps, stream, zero_copy)
    local entries = data.entries or {}
    for index = #entries, 1, -1 do
        if entries[index].key == key then
            table.remove(entries, index)
        end
    end
    entries[#entries + 1] = {
        key = key,
        threads = threads,
        fps = fps,
        width = stream.width,
        height = stream.height,
        pix_fmt = stream.pix_fmt,
        bits_per_raw_sample = stream.bits_per_raw_sample,
        zero_copy = zero_copy or "unknown",
        updated = os.date("!%Y-%m-%dT%H:%M:%SZ"),
        updated_unix = os.time(),
    }
    while #entries > 128 do
        table.remove(entries, 1)
    end
    data.version = CACHE_VERSION
    data.entries = entries
end

local function cache_store_failure(data, key, stream, reason)
    local entries = data.entries or {}
    for index = #entries, 1, -1 do
        if entries[index].key == key then
            table.remove(entries, index)
        end
    end
    entries[#entries + 1] = {
        key = key,
        failed = true,
        threads = math.floor(tonumber(o.fallback_threads) or 4),
        reason = tostring(reason or "probe failed"),
        width = stream.width,
        height = stream.height,
        pix_fmt = stream.pix_fmt,
        bits_per_raw_sample = stream.bits_per_raw_sample,
        updated = os.date("!%Y-%m-%dT%H:%M:%SZ"),
        updated_unix = os.time(),
    }
    while #entries > 128 do
        table.remove(entries, 1)
    end
    data.version = CACHE_VERSION
    data.entries = entries
end

local function parse_stream(stdout)
    local parsed = utils.parse_json(stdout or "")
    if type(parsed) ~= "table" or type(parsed.streams) ~= "table" or not parsed.streams[1] then
        return nil
    end
    local stream = parsed.streams[1]
    if type(stream) ~= "table" or type(stream.codec_name) ~= "string" or stream.codec_name == "" then
        return nil
    end
    if stream.codec_name ~= "jpeg2000" then
        return nil, "codec is " .. stream.codec_name
    end
    stream.width = tonumber(stream.width)
    stream.height = tonumber(stream.height)
    stream.bits_per_raw_sample = tonumber(stream.bits_per_raw_sample)
    return stream
end

local function has_gpu_evidence(stderr)
    stderr = tostring(stderr or "")
    return stderr:find(PROBE_MARKER, 1, true) ~= nil
end

local function parsed_transfer_counters(stderr)
    local text = tostring(stderr or "")
    local dtoh = 0
    local pack = 0
    local found = false
    for line in text:gmatch("[^\r\n]+") do
        if line:find("transfer counters:", 1, true) then
            found = true
            dtoh = dtoh + (tonumber(line:match("DtoH calls=(%d+)")) or 0)
            pack = pack + (tonumber(line:match("CPU pack calls=(%d+)")) or 0)
        end
    end
    return dtoh, pack, found
end

local function update_zero_copy_report(stderr)
    if not has_gpu_evidence(stderr) then
        return
    end
    report_state.marker_seen = true
    local dtoh, pack = parsed_transfer_counters(stderr)
    report_state.dtoh_calls = report_state.dtoh_calls + dtoh
    report_state.pack_calls = report_state.pack_calls + pack
    if dtoh > 0 or pack > 0 then
        report_state.zero_copy = "not-confirmed"
    elseif report_state.zero_copy ~= "not-confirmed" then
        report_state.zero_copy = "confirmed"
    end
end

local function parsed_probe_frames(stdout, requested)
    local last = 0
    for line in tostring(stdout or ""):gmatch("[^\r\n]+") do
        local value = tonumber(line:match("^frame=%s*(%d+)"))
        if value then
            last = value
        end
    end
    if last < 1 then
        return nil
    end
    return math.min(last, requested)
end

local function parsed_probe_rtime(stderr)
    local value = tostring(stderr or ""):match("rtime=([%d%.]+)s")
    value = tonumber(value)
    if value and value > 0 then
        return value
    end
    return nil
end

local function median(values)
    local sorted = {}
    for index, value in ipairs(values) do
        sorted[index] = value
    end
    table.sort(sorted)
    local count = #sorted
    if count == 0 then
        return nil
    end
    if count % 2 == 1 then
        return sorted[(count + 1) / 2]
    end
    return (sorted[count / 2] + sorted[count / 2 + 1]) / 2
end

local function stream_cache_key(path)
    return path .. "|" .. file_token(path)
end

local prores_vulkan_properties = {
    {name = "hwdec", value = "vulkan"},
    {name = "gpu-api", value = "vulkan"},
    {name = "gpu-context", value = "winvk"},
}

local function restore_prores_vulkan_options()
    local saved = prores_saved_options
    if not saved then
        return
    end

    for _, item in ipairs(prores_vulkan_properties) do
        local current = mp.get_property(item.name, "")
        -- Preserve an explicit user change made while the ProRes file was
        -- playing. Restore only options that still carry our override.
        if current == item.value then
            mp.set_property(item.name, saved[item.name])
        else
            msg.verbose("prores-vulkan: keeping user change to " .. item.name)
        end
    end
    msg.info("prores-vulkan: restored the configured video options")
    prores_saved_options = nil
end

local function select_prores_vulkan()
    if prores_saved_options then
        return true
    end

    local saved = {}
    for _, item in ipairs(prores_vulkan_properties) do
        saved[item.name] = mp.get_property(item.name, "")
    end
    prores_saved_options = saved

    local failed = {}
    for _, item in ipairs(prores_vulkan_properties) do
        mp.set_property(item.name, item.value)
        if mp.get_property(item.name, "") ~= item.value then
            failed[#failed + 1] = item.name
        end
    end

    if #failed > 0 then
        msg.warn("prores-vulkan: could not set " .. table.concat(failed, ", "))
        return false
    end

    msg.info("prores-vulkan: selected Vulkan Video for ProRes"
        .. " (hwdec=vulkan, gpu-api=vulkan, gpu-context=winvk)")
    return true
end

local jpeg2000_cuda_properties = {
    {name = "hwdec", value = "nvdec"},
    {name = "gpu-api", value = "d3d11"},
    {name = "gpu-context", value = "d3d11"},
}

local av1_dav1d_properties = {
    {name = "vd", value = "libdav1d"},
}

local function restore_av1_dav1d_options()
    local saved = av1_saved_options
    if not saved then
        return
    end

    for _, item in ipairs(av1_dav1d_properties) do
        local current = mp.get_property(item.name, "")
        -- Preserve an explicit user decoder change made while the AV1 file
        -- was playing. Restore only the value selected by this script.
        if current == item.value then
            mp.set_property(item.name, saved[item.name])
        else
            msg.verbose("av1-dav1d: keeping user change to " .. item.name)
        end
    end
    msg.info("av1-dav1d: restored the configured video decoder")
    av1_saved_options = nil
end

local function pause_for_av1_selection()
    if av1_pause_override then
        return
    end

    local current = pause_state()
    if current then
        return
    end

    local ok, error_string = set_pause_state(true)
    if not ok then
        msg.warn("av1-dav1d: could not pause before decoder selection: " .. tostring(error_string))
        return
    end
    av1_pause_override = {previous = current, value = true}
end

local function restore_av1_pause()
    local override = av1_pause_override
    if not override then
        return
    end
    av1_pause_override = nil

    -- Preserve an explicit pause change made while the decoder was selected.
    if pause_state() ~= override.value then
        msg.verbose("av1-dav1d: keeping user pause change")
        return
    end
    local ok, error_string = set_pause_state(override.previous)
    if not ok then
        msg.warn("av1-dav1d: could not restore playback pause state: " .. tostring(error_string))
    end
end

local function select_av1_dav1d()
    if av1_saved_options then
        return true
    end

    local saved = {}
    for _, item in ipairs(av1_dav1d_properties) do
        saved[item.name] = mp.get_property(item.name, "")
    end
    av1_saved_options = saved

    local failed = {}
    for _, item in ipairs(av1_dav1d_properties) do
        local ok = mp.set_property(item.name, item.value)
        if ok == false or mp.get_property(item.name, "") ~= item.value then
            failed[#failed + 1] = item.name
        end
    end

    if #failed > 0 then
        msg.warn("av1-dav1d: could not set " .. table.concat(failed, ", "))
        for _, item in ipairs(av1_dav1d_properties) do
            if mp.get_property(item.name, "") == item.value then
                mp.set_property(item.name, saved[item.name])
            end
        end
        av1_saved_options = nil
        return false
    end

    msg.info("av1-dav1d: selected dav1d 1.6.0 for software AV1 decoding")
    return true
end

local function hardware_decoder_active()
    local hwdec = trim(mp.get_property("hwdec-current", "no")):lower()
    return hwdec ~= "" and hwdec ~= "no" and hwdec ~= "software"
end

local function handle_av1_file_loaded()
    if not av1_pending or not o.av1_dav1d then
        return
    end

    if hardware_decoder_active() then
        av1_pending = false
        restore_av1_pause()
        msg.info("av1-dav1d: keeping active hardware AV1 decoder "
            .. mp.get_property("hwdec-current", "unknown"))
        return
    end

    local configured_vd = trim(mp.get_property("vd", "")):lower()
    if configured_vd:find("libdav1d", 1, true) then
        av1_pending = false
        restore_av1_pause()
        return
    end

    -- The decoder is already initialized with the configured path. Do not
    -- issue a late video-reload here: a failed native AV1 decoder may not have
    -- a reloadable video track yet. Normal mpv decoder ordering selects
    -- libdav1d for software fallback when hardware was requested but is not
    -- available. Explicit software profiles were selected above, before
    -- decoder creation.
    av1_pending = false
    restore_av1_pause()
end

local function restore_jpeg2000_cuda_options()
    local saved = jpeg2000_saved_options
    if not saved then
        return
    end

    for _, item in ipairs(jpeg2000_cuda_properties) do
        local current = mp.get_property(item.name, "")
        -- Preserve an explicit user change made while the JPEG 2000 file was
        -- playing. Restore only options that still carry our override.
        if current == item.value then
            mp.set_property(item.name, saved[item.name])
        else
            msg.verbose("jpeg2000-cuda: keeping user change to " .. item.name)
        end
    end
    msg.info("jpeg2000-cuda: restored the configured video options")
    jpeg2000_saved_options = nil
end

local function select_jpeg2000_cuda()
    if jpeg2000_saved_options then
        return true
    end

    local saved = {}
    for _, item in ipairs(jpeg2000_cuda_properties) do
        saved[item.name] = mp.get_property(item.name, "")
    end
    jpeg2000_saved_options = saved

    local failed = {}
    for _, item in ipairs(jpeg2000_cuda_properties) do
        mp.set_property(item.name, item.value)
        if mp.get_property(item.name, "") ~= item.value then
            failed[#failed + 1] = item.name
        end
    end

    if #failed > 0 then
        msg.warn("jpeg2000-cuda: could not set " .. table.concat(failed, ", "))
        for _, item in ipairs(jpeg2000_cuda_properties) do
            if mp.get_property(item.name, "") == item.value then
                mp.set_property(item.name, saved[item.name])
            end
        end
        jpeg2000_saved_options = nil
        return false
    end

    msg.info("jpeg2000-cuda: selected CUDA JPEG 2000 path"
        .. " (hwdec=nvdec, gpu-api=d3d11, gpu-context=d3d11)")
    return true
end

local function probe_video_codec(path)
    if not path or path == "" or path:match("^%a[%w+.-]*://") then
        return nil
    end

    local ffprobe = find_tool(o.ffprobe_path, "ffprobe.exe")
    if not ffprobe then
        msg.verbose("video-path: bundled ffprobe is unavailable")
        return nil
    end

    local result
    local ok, error_message = pcall(function()
        result = mp.command_native({
            _name = "subprocess",
            playback_only = false,
            capture_stdout = true,
            capture_stderr = true,
            args = {
                ffprobe,
                "-v", "error",
                "-probesize", "1M",
                "-analyzeduration", "1M",
                "-select_streams", "v:0",
                "-show_entries", "stream=codec_name",
                "-of", "default=nw=1:nk=1",
                "-i", path,
            },
        })
    end)
    if not ok then
        msg.warn("video-path: ffprobe failed: " .. tostring(error_message))
        return nil
    end
    if not result or result.status ~= 0 then
        msg.verbose("video-path: ffprobe did not classify the file")
        return nil
    end

    return trim(result.stdout):lower()
end

local function detect_video_path(path)
    if not o.enabled then
        return
    end

    local codec = probe_video_codec(path)
    if codec == "jpeg2000" then
        if select_jpeg2000_cuda() then
            -- Pause before decoder/VO initialization so the first frame is
            -- not presented while the asynchronous profile probe is being
            -- prepared.
            pause_for_probe()
        end
        return
    end
    if codec == "av1" and o.av1_dav1d then
        -- Pause immediately so the first frame is never shown while the
        -- decoder path is being selected. With an explicitly software hwdec
        -- profile, select dav1d before mpv creates the decoder. This avoids
        -- opening the native AV1 decoder first and trying to reload it after
        -- a failed hardware initialization.
        stream_cache[stream_cache_key(path)] = false
        av1_pending = true
        pause_for_av1_selection()
        local hwdec = trim(mp.get_property("hwdec", "")):lower()
        if hwdec == "no" or hwdec == "software" then
            if not select_av1_dav1d() then
                av1_pending = false
                restore_av1_pause()
            end
        end
        return
    end
    if codec ~= "prores" or not o.prores_vulkan then
        return
    end

    -- The JPEG 2000 hook runs later at priority 40. Mark ProRes as a known
    -- non-JPEG 2000 stream so that hook does not launch a second ffprobe.
    stream_cache[stream_cache_key(path)] = false
    select_prores_vulkan()
end

local function finish_hook(hook, my_session)
    if active_hook ~= hook or my_session ~= session then
        return
    end
    restore_probe_pause()
    active_hook = nil
    local was_deferred = active_hook_deferred
    active_hook_deferred = false
    if was_deferred then
        hook:cont()
    end
end

local function apply_fallback(hook, my_session, reason)
    msg.warn("jpeg2000-autotune: using fallback " .. tostring(o.fallback_threads) .. " threads (" .. tostring(reason) .. ")")
    report_state.mode = "fallback"
    report_state.reason = reason
    if report_state.zero_copy ~= "confirmed" and report_state.zero_copy ~= "not-confirmed" then
        report_state.zero_copy = "unknown"
    end
    apply_threads(o.fallback_threads, "fallback")
    if report_state.visible then
        if report_state.progress_total <= 0 then
            report_state.progress_total = 1
            report_state.progress_done = 1
        end
        finish_report()
    end
    finish_hook(hook, my_session)
end

local function skip_without_override(hook, my_session, reason)
    msg.verbose("jpeg2000-autotune: skipping without changing hwdec-threads (" .. tostring(reason) .. ")")
    report_skip(reason)
    finish_hook(hook, my_session)
end

local function probe_failure_reason(spawned, result, error_string, timed_out)
    local details = {}
    local callback_error = trim(error_string)
    local result_error = result and trim(result.error_string or result.error) or ""
    local stderr = result and trim(result.stderr) or ""
    local status = result and result.status

    if status ~= nil then
        details[#details + 1] = "status=" .. tostring(status)
    end
    if timed_out then
        details[#details + 1] = "timeout; subprocess aborted"
    elseif callback_error ~= "" then
        details[#details + 1] = callback_error
    elseif result_error ~= "" then
        details[#details + 1] = result_error
    elseif stderr ~= "" then
        details[#details + 1] = stderr:gsub("%s+", " ")
    end
    if not spawned and not timed_out then
        details[#details + 1] = "subprocess did not start"
    end
    if #details == 0 then
        details[1] = "decoder did not report CUDA"
    end

    local result_text = table.concat(details, "; ")
    if #result_text > 240 then
        result_text = result_text:sub(1, 240) .. "..."
    end
    return result_text
end

local function probe_failure_is_terminal(spawned, result, error_string)
    local text = string.lower(table.concat({
        tostring(error_string or ""),
        tostring(result and result.error_string or ""),
        tostring(result and result.stderr or ""),
    }, " "))
    if text:find("timeout", 1, true) then
        return false
    end
    if not spawned then
        return true
    end
    return text:find("unknown decoder", 1, true) ~= nil
        or text:find("no such decoder", 1, true) ~= nil
        or text:find("nvjpeg2k_0.dll not found", 1, true) ~= nil
        or text:find("nvcuda.dll not found", 1, true) ~= nil
        or text:find("cuda device", 1, true) ~= nil
        or text:find("using software jpeg2000", 1, true) ~= nil
        or text:find("stream is not supported on the gpu", 1, true) ~= nil
end

local function start_measurements(hook, my_session, path, stream, ffmpeg, key)
    local candidates = parse_candidates(o.candidates)
    local frames = frame_count()
    local repeats = probe_repeat_count()
    local cache_file = cache_path()
    local deadline = mp.get_time() + probe_budget_seconds()
    local samples = {}
    local candidate_index = 1
    local repeat_index = 1
    local last_failure = "all GPU probes failed"
    local stop_after_failure = false
    local had_candidate_failure = false
    local completed_runs = 0

    report_state.mode = "running"
    pause_for_probe()
    report_state.visible = true
    report_state.progress_done = 0
    report_state.progress_total = #candidates * repeats
    report_state.probe_started = nil
    report_state.probe_estimate = 4
    report_state.candidate = nil
    report_state.repeat_index = 0
    report_state.repeats = repeats
    report_state.frames = frames
    report_state.results = {}
    report_state.selected_threads = nil
    report_state.selected_source = nil
    report_state.reason = nil
    report_state.zero_copy = "checking"
    report_state.marker_seen = false
    report_state.dtoh_calls = 0
    report_state.pack_calls = 0
    if o.show_osd then
        start_gpu_monitor()
    end
    update_report()

    local function store_result(threads, fps)
        samples[threads] = samples[threads] or {}
        samples[threads][#samples[threads] + 1] = fps
    end

    local function refresh_report_results()
        local values = {}
        for _, threads in ipairs(candidates) do
            local sample_values = samples[threads]
            if sample_values and #sample_values > 0 then
                values[#values + 1] = {
                    threads = threads,
                    fps = median(sample_values),
                    samples = sample_values,
                }
            end
        end
        report_state.results = values
    end

    local function finish_measurements()
        local results = {}
        for _, threads in ipairs(candidates) do
            local values = samples[threads]
            if values and #values > 0 then
                results[#results + 1] = {
                    threads = threads,
                    fps = median(values),
                    samples = values,
                }
            end
        end
        report_state.results = results
        local complete = candidate_index > #candidates and not had_candidate_failure
        if complete then
            report_state.progress_done = report_state.progress_total
        else
            report_state.progress_done = math.min(report_state.progress_total, completed_runs)
        end
        report_state.candidate = nil
        -- Take one final sample while the panel is still visible, then stop
        -- telemetry together with the completed GUI report.
        stop_gpu_monitor(true)

        local latest = load_cache(cache_file)
        if #results == 0 then
            cache_store_failure(latest, key, stream, last_failure)
            save_cache(cache_file, latest)
            apply_fallback(hook, my_session, last_failure)
            restore_probe_pause()
            return
        end

        table.sort(results, function(a, b)
            if a.fps == b.fps then
                return a.threads < b.threads
            end
            return a.fps > b.fps
        end)
        local fastest = results[1]
        local threshold = fastest.fps * (1 - selection_margin_fraction())
        local best = fastest
        for _, item in ipairs(results) do
            if item.fps >= threshold and item.threads < best.threads then
                best = item
            end
        end

        if complete then
            cache_store(latest, key, best.threads, best.fps, stream, report_state.zero_copy)
            save_cache(cache_file, latest)
        else
            msg.warn("jpeg2000-autotune: probe set incomplete; applying the best temporary result without a positive cache entry")
        end

        local summary = {}
        for _, item in ipairs(results) do
            summary[#summary + 1] = item.threads .. "=" .. string.format("%.2f", item.fps)
                .. "fps/" .. #item.samples
        end
        msg.info("jpeg2000-autotune: probe results (" .. (complete and "complete" or "partial") .. ") "
            .. table.concat(summary, ", ")
            .. "; selected " .. best.threads .. " (" .. string.format("%.1f", selection_margin_fraction() * 100)
            .. "% margin)")
        report_state.mode = complete and "complete" or "partial"
        report_state.selected_threads = best.threads
        report_state.selected_source = complete and "probe" or "partial-probe"
        apply_threads(best.threads, complete and "probe" or "partial-probe")
        finish_report()
        restore_probe_pause()
        finish_hook(hook, my_session)
    end

    local function next_measurement()
        if my_session ~= session or active_hook ~= hook then
            return
        end

        local threads = candidates[candidate_index]
        if not threads or stop_after_failure or mp.get_time() >= deadline then
            if mp.get_time() >= deadline and threads then
                last_failure = "probe budget exhausted"
            end
            finish_measurements()
            return
        end

        report_state.candidate = threads
        report_state.repeat_index = repeat_index
        report_state.probe_started = mp.get_time()
        report_state.progress_done = completed_runs
        update_report()
        msg.info("jpeg2000-autotune: probing " .. threads .. " GPU threads, sample "
            .. repeat_index .. "/" .. repeats .. " for " .. frames .. " frames")
        local args = {
            ffmpeg,
            "-nostdin",
            "-hide_banner",
            "-loglevel", "info",
            "-benchmark",
            "-hwaccel", "cuda",
            "-hwaccel_output_format", "cuda",
            "-threads:v", tostring(threads),
            "-c:v", "jpeg2000_nvjpeg",
            "-stream_loop", "-1",
            "-i", path,
            "-map", "0:v:0",
            "-frames:v", tostring(frames),
            "-an",
            "-sn",
            "-dn",
            "-progress", "pipe:1",
            "-f", "null",
            "NUL",
        }
        local remaining = deadline - mp.get_time()
        if remaining <= 0 then
            last_failure = "probe budget exhausted"
            next_measurement()
            return
        end

        run_async(args, math.min(timeout_seconds(), remaining), function(spawned, result, error_string, elapsed, timed_out)
            if my_session ~= session or active_hook ~= hook then
                return
            end
            if elapsed and elapsed > 0 then
                local estimate = tonumber(report_state.probe_estimate) or elapsed
                report_state.probe_estimate = math.max(1, estimate * 0.5 + elapsed * 0.5)
            end
            local actual_frames = result and parsed_probe_frames(result.stdout, frames)
            local measured_time = result and parsed_probe_rtime(result.stderr) or nil
            local measurement_ok = spawned and result and result.status == 0 and has_gpu_evidence(result.stderr)
                and actual_frames and measured_time
            if measurement_ok then
                update_zero_copy_report(result.stderr or "")
                local fps = actual_frames / measured_time
                store_result(threads, fps)
                completed_runs = completed_runs + 1
                refresh_report_results()
                msg.info("jpeg2000-autotune: " .. threads .. " threads = "
                    .. string.format("%.2f", fps) .. " FPS (" .. actual_frames .. " frames, rtime "
                    .. string.format("%.3f", measured_time) .. "s)")
            else
                last_failure = probe_failure_reason(spawned, result, error_string, timed_out)
                msg.warn("jpeg2000-autotune: probe failed at " .. threads .. " threads: " .. last_failure)
                had_candidate_failure = true
                if probe_failure_is_terminal(spawned, result, error_string) then
                    stop_after_failure = true
                end
                completed_runs = completed_runs + math.max(1, repeats - repeat_index + 1)
            end
            report_state.candidate = nil
            report_state.probe_started = nil
            report_state.progress_done = math.min(report_state.progress_total, completed_runs)
            report_state.results = report_state.results or {}
            update_report()
            if stop_after_failure then
                -- The terminal failure will finish the measurement set below.
            elseif not measurement_ok then
                -- A failed candidate cannot become reliable with more repeats.
                -- Move on immediately so it does not consume the whole budget.
                candidate_index = candidate_index + 1
                repeat_index = 1
            else
                if repeat_index >= repeats then
                    candidate_index = candidate_index + 1
                    repeat_index = 1
                else
                    repeat_index = repeat_index + 1
                end
            end
            next_measurement()
        end)
    end

    -- Let mpv process the pause property before the first external decoder
    -- process starts. Without this yield, a fast first probe can overlap the
    -- last frame presented by the player even though the property was set.
    probe_start_timer = mp.add_timeout(0.05, function()
        probe_start_timer = nil
        if my_session ~= session or active_hook ~= hook then
            return
        end
        if probe_pause_override and not pause_state() then
            local ok, error_string = set_pause_state(true)
            if not ok then
                msg.warn("jpeg2000-autotune: could not confirm playback pause before thread probe: "
                    .. tostring(error_string))
            end
        end
        next_measurement()
    end)
end

local function start_autotune(hook, my_session, path)
    local ffprobe = find_tool(o.ffprobe_path, "ffprobe.exe")
    if not ffprobe then
        skip_without_override(hook, my_session, "ffprobe helper is unavailable")
        return
    end

    local metadata_key = stream_cache_key(path)
    local cached_stream = stream_cache[metadata_key]
    if cached_stream ~= nil then
        if cached_stream then
            -- The stream was already classified during this mpv session.
            -- Continue below without launching ffprobe a second time.
        else
            finish_hook(hook, my_session)
            return
        end
    end

    local metadata_args = {
        ffprobe,
        "-v", "error",
        "-probesize", "16M",
        "-analyzeduration", "5M",
        "-select_streams", "v:0",
        "-show_entries", "stream=codec_name,width,height,pix_fmt,bits_per_raw_sample",
        "-of", "json",
        "-i", path,
    }

    local function tune_stream(stream)
        if not stream then
            finish_hook(hook, my_session)
            return
        end
        -- A very short file can reach EOF while the metadata ffprobe is
        -- still finishing. Do not start a new decoder probe after playback
        -- has already ended; the next file gets a fresh session instead.
        if mp.get_property_bool("eof-reached", false)
            or mp.get_property_bool("idle-active", false) then
            msg.verbose("jpeg2000-autotune: skipping probe because the file reached EOF")
            finish_hook(hook, my_session)
            return
        end

        begin_report(path, stream)
        local ffmpeg = find_tool(o.ffmpeg_path, "ffmpeg.exe")
        if not ffmpeg then
            skip_without_override(hook, my_session, "ffmpeg helper is unavailable")
            return
        end
        if not has_nvidia_gpu() then
            report_state.gpu = "NVIDIA CUDA GPU not detected"
            update_report()
            skip_without_override(hook, my_session, "NVIDIA GPU is unavailable")
            return
        end
        report_state.gpu = gpu_signature or "NVIDIA detected"
        update_report()

        local key = cache_key(stream, ffmpeg, ffprobe)
        local cache_file = cache_path()
        local data = load_cache(cache_file)
        local cached = cache_lookup(data, key)
        if cached then
            local source = cached.failed and "failure-cache" or "cache"
            report_state.mode = cached.failed and "fallback" or "cached"
            report_state.progress_total = 1
            report_state.progress_done = 1
            report_state.selected_threads = cached.threads
            report_state.selected_source = source
            report_state.reason = cached.failed and cached.reason or nil
            if cached.zero_copy == true or cached.zero_copy == "confirmed" then
                report_state.zero_copy = "cached-confirmed"
            elseif cached.zero_copy == "not-confirmed" then
                report_state.zero_copy = "cached-not-confirmed"
            else
                report_state.zero_copy = cached.failed and "unknown" or "cached-unknown"
            end
            apply_threads(cached.threads, source)
            finish_report()
            finish_hook(hook, my_session)
            return
        end

        msg.info("jpeg2000-autotune: no cache entry for profile "
            .. stream_profile_token(stream) .. "; measuring GPU thread counts")
        start_measurements(hook, my_session, path, stream, ffmpeg, key)
    end

    if cached_stream then
        tune_stream(cached_stream)
        return
    end

    run_async(metadata_args, metadata_timeout_seconds(), function(spawned, result, error_string, elapsed, timed_out)
        if my_session ~= session or active_hook ~= hook then
            return
        end
        if not spawned or not result or result.status ~= 0 then
            skip_without_override(hook, my_session, "ffprobe failed: " .. probe_failure_reason(spawned, result, error_string, timed_out))
            return
        end

        local stream, parse_error = parse_stream(result.stdout)
        if not stream then
            if parse_error then
                -- Cache only a definite non-JPEG 2000 codec. Invalid or
                -- incomplete ffprobe output can recover on the next load.
                stream_cache[metadata_key] = false
                msg.debug("jpeg2000-autotune: skipping file: " .. parse_error)
            end
            finish_hook(hook, my_session)
            return
        end
        stream_cache[metadata_key] = stream
        tune_stream(stream)
    end)
end

local function update_renderer_status()
    if report_state.path == "" then
        return
    end

    local vo = mp.get_property("current-vo", "")
    local hwdec = mp.get_property("hwdec-current", "no")
    local interop = mp.get_property("hwdec-interop", "")
    local pixfmt = mp.get_property("video-params/pixelformat", "")
    local hw_pixfmt = mp.get_property("video-params/hw-pixelformat", "")
    local configured = mp.get_property_native("vo-configured") == true
    local status, detail

    if not configured or vo == "" then
        status = "waiting"
        detail = "waiting for mpv to present a frame"
    elseif vo ~= "gpu" and vo ~= "gpu-next" then
        status = "unavailable"
        detail = "GPU renderer is unavailable"
    elseif hwdec == "no" then
        status = "software"
        detail = "software frame at the renderer"
    elseif (pixfmt == "cuda" or pixfmt:match("^cuda%[")) and interop:find("cuda", 1, true) then
        local format = pixfmt:match("^cuda%[(.-)%]") or hw_pixfmt or "frame"
        if format == "" then
            format = "frame"
        end
        status = "active"
        detail = "CUDA " .. format .. " -> " .. vo .. " / " .. interop
    elseif hwdec ~= "" and interop ~= "" then
        status = "hardware"
        detail = hwdec .. " hardware path active; CUDA path not used"
    else
        status = "unverified"
        detail = "CUDA renderer path could not be confirmed"
    end

    if report_state.renderer_status ~= status or report_state.renderer_detail ~= detail then
        report_state.renderer_status = status
        report_state.renderer_detail = detail
        update_report()
        msg.info("jpeg2000-autotune: live renderer path=" .. detail)
    end
end

mp.register_event("playback-restart", function()
    update_renderer_status()
    stop_timer(power_profile_timeout)
    power_profile_timeout = nil
    if power_profile.state == "waiting" then
        power_profile_timeout = mp.add_timeout(3, function()
            power_profile_timeout = nil
            if power_profile.state == "waiting" then
                power_profile.state = "unconfirmed"
                update_report()
            end
        end)
    end
end)

mp.register_event("start-file", function()
    session = session + 1
    cancel_active_job()
    cancel_deferred_load()
    reset_gpu_monitor()
    hide_report()
    clear_report_state()
    reset_power_profile_status()
    restore_override()
    restore_probe_pause()
    restore_prores_vulkan_options()
    restore_jpeg2000_cuda_options()
    restore_av1_dav1d_options()
    restore_av1_pause()
    av1_pending = false
end)

mp.register_event("file-loaded", function()
    local ok, error_message = pcall(handle_av1_file_loaded)
    if not ok then
        msg.warn("av1-dav1d: selection failed: " .. tostring(error_message))
        av1_pending = false
        restore_av1_dav1d_options()
        restore_av1_pause()
    end
end)

mp.register_event("end-file", function()
    session = session + 1
    cancel_active_job()
    cancel_deferred_load()
    reset_gpu_monitor()
    hide_report()
    restore_override()
    restore_probe_pause()
    restore_prores_vulkan_options()
    restore_jpeg2000_cuda_options()
    restore_av1_dav1d_options()
    restore_av1_pause()
    av1_pending = false
end)

mp.register_event("shutdown", function()
    session = session + 1
    cancel_active_job()
    cancel_deferred_load()
    reset_gpu_monitor()
    hide_report()
    restore_override()
    restore_probe_pause()
    restore_prores_vulkan_options()
    restore_jpeg2000_cuda_options()
    restore_av1_dav1d_options()
    restore_av1_pause()
    av1_pending = false
end)

-- mpv has not populated video-format yet at on_load. A short local ffprobe
-- classification is therefore used before the decoder and VO are initialized.
-- Priority 10 runs before the JPEG 2000 tuning hook at priority 40.
mp.add_hook("on_load", 10, function(hook)
    local ok, error_message = pcall(function()
        detect_video_path(mp.get_property("path", ""))
    end)
    if not ok then
        msg.warn("video-path: detection failed: " .. tostring(error_message))
    end
end)

mp.add_hook("on_load", 40, function(hook)
    if not o.enabled then
        return
    end

    local path = mp.get_property("path", "")
    if path == "" or path:match("^%a[%w+.-]*://") then
        return
    end

    -- video-format is not populated at on_load in this mpv generation, so
    -- ffprobe is deliberately used to avoid probing non-JPEG2000 videos.
    -- The probe is deliberately backgrounded. Keeping this hook deferred
    -- makes mpv wait for ffprobe/ffmpeg during shutdown, so the player cannot
    -- close while the first profile is being measured.
    active_hook = hook
    active_hook_deferred = false
    local my_session = session
    start_autotune(hook, my_session, path)
end)

msg.info("jpeg2000-autotune: enabled=" .. tostring(o.enabled)
    .. ", fallback=" .. tostring(o.fallback_threads)
    .. ", frames=" .. tostring(frame_count())
    .. ", candidates=" .. tostring(o.candidates)
    .. ", repeats=" .. tostring(probe_repeat_count())
    .. ", margin=" .. tostring(selection_margin_fraction())
    .. ", budget=" .. tostring(probe_budget_seconds()) .. "s"
    .. ", prores_vulkan=" .. tostring(o.prores_vulkan))
