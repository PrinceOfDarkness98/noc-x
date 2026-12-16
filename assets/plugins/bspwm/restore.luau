local directory = noctalia.pluginDataDir()
if directory and (noctalia.fileExists(directory .. "/settings.json") or noctalia.fileExists(directory .. "/tiling.json")) then
    noctalia.runAsync({"python3", noctalia.pluginDir() .. "/bspwm_config.py", "restore", directory}, function(result)
        local data = noctalia.json.decode(result.stdout)
        local warning = data and (data.error or data.warning) or result.stderr
        if warning and warning ~= "" then noctalia.log(warning) end
    end)
end
