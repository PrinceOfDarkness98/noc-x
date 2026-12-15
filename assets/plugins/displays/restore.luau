local function run(action)
    local directory = noctalia.pluginDataDir()
    if not directory or not noctalia.fileExists(directory .. "/profiles.json") then return end
    noctalia.runAsync({"python3", noctalia.pluginDir() .. "/display.py", action, directory}, function(result)
        local data = noctalia.json.decode(result.stdout or "")
        local warning = data and data.error or result.stderr
        if warning and warning ~= "" then noctalia.log(warning) end
    end, 30000)
end

run("restore")

-- display.py skips the apply when the layout already matches the profile, and skips repeats of the same
-- profile inside its guard window, so the output change caused by applying a profile does not loop.
function onOutputsChanged()
    run("hotplug")
end
