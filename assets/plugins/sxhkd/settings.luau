local presets = require("./presets.luau")
local actions, labels = {"Custom command"}, {}
for _, preset in ipairs(presets) do
    table.insert(actions, preset[2])
    labels[preset[3]] = preset[2]
end

local state, draft, message, search = nil, nil, "", ""
local busy, confirm, recording, generation = false, false, false, 0
local apps, collapsed, unbound, conflicts = nil, {}, false, nil
local render

local function run(action, ...)
    if busy then return end
    local argv = {"python3", noctalia.pluginDir() .. "/key_editor.py", action, ...}
    busy, message = true, "Working…"
    if action == "capture" then
        recording = true
        panel.close()
    else
        render()
    end
    local function finished(result)
        busy = false
        local data = noctalia.json.decode(result.stdout or "")
        if not data or data.error then
            message = data and data.error or "Failed to run the shortcut editor."
        elseif data.conflicts then
            local used = {}
            for _, c in ipairs(data.conflicts) do
                table.insert(used, (c.label ~= "" and c.label or c.command) .. (c.source == "user" and " (sxhkdrc)" or ""))
            end
            conflicts, message = data.conflicts, "Already used by " .. table.concat(used, ", ") .. ". Replace?"
        elseif data.apps then
            apps, message = data.apps, ""
        elseif data.chord or data.cancelled then
            if data.chord then draft.keys = data.chord end
            message = ""
        else
            state, draft, confirm, conflicts = data, nil, false, nil
            if action == "save" or action == "replace" then unbound, search = false, "" end
            message = action == "list" and "" or (action == "reload" and "Reloaded sxhkd" or "Saved. Reload sxhkd to activate changes.")
        end
        generation += 1
        if recording then
            recording = false
            noctalia.togglePanel("x11/sxhkd:settings")
        else
            render()
        end
    end
    if not noctalia.runAsync(argv, finished, 15000) then finished({}) end
end

local function button(text, fn, variant, enabled)
    return ui.button({text = text, enabled = not busy and enabled ~= false, variant = variant or "outline", onClick = fn})
end

local function row(items)
    return ui.row({align = "center", gap = 10}, items)
end

local function edit(binding)
    apps, conflicts = nil, nil
    draft = table.clone(binding)
    if binding.source == "user" then
        -- Overrides go to the Noc-X file; the user's sxhkdrc is never written.
        draft.line, draft.override = -1, true
    end
    confirm, message = false, ""
    generation += 1
    render()
end

local function list(rows, buttons)
    local bindings, bound = {}, {}
    for _, group in ipairs(state.bindings) do
        if group.members then
            for i, member in ipairs(group.members) do
                table.insert(bindings, {line = group.line .. ":" .. (i - 1), section = group.section,
                    label = group.label, keys = member.keys, command = member.command, source = group.source,
                    shadowed = group.shadowed})
            end
        else
            table.insert(bindings, group)
        end
    end
    if unbound then
        for _, b in ipairs(bindings) do bound[b.command] = true end
        bindings = {}
        for _, p in ipairs(presets) do
            if not bound[p[3]] then
                table.insert(bindings, {line = -1, section = p[1], label = p[2], command = p[3], keys = p[4] or "",
                    directional = p[4] ~= nil})
            end
        end
    end
    local last
    for _, b in ipairs(bindings) do
        local title = b.label ~= "" and b.label or labels[b.command] or b.command
        local text = string.lower(table.concat({b.section, title, b.keys, b.command}, " "))
        local matches = true
        for word in string.gmatch(string.lower(search), "%S+") do
            if not string.find(text, word, 1, true) then matches = false break end
        end
        if matches then
            if last ~= b.section then
                last = b.section
                table.insert(rows, ui.button({text = last, glyph = collapsed[b.section] and "chevron-right" or "chevron-down",
                    contentAlign = "start", variant = "ghost", onClick = function()
                        collapsed[b.section] = not collapsed[b.section]
                        render()
                    end}))
            end
            if search == "" and collapsed[b.section] then continue end
            local items = {
                ui.column({width = 216, padding = 7, radius = 8, fill = "surface_container_highest"}, {
                    ui.label({text = unbound and "Unassigned" or b.keys, maxLines = 2}),
                }),
                ui.label({text = title, flexGrow = 1, maxLines = 2}),
                ui.label({text = b.shadowed and "Shadowed" or (b.source == "noc-x" and "Override" or "")}),
            }
            if b.source == "user" then
                table.insert(items, button("Unbind", function()
                    run("replace", state.path, state.revision, "-1", "Unbound", b.keys, "true", "Unbound: " .. title)
                end))
            end
            table.insert(items, button(unbound and "Assign" or (b.source == "user" and "Override" or "Edit"),
                function() edit(b) end))
            local key = unbound and b.command or (b.source or "") .. (b.file or "") .. b.line
            table.insert(rows, ui.row({key = key, align = "center", gap = 8}, items))
        end
    end
    if #rows == 0 then table.insert(rows, ui.label({text = "No matching shortcuts"})) end
    if state.running and not state.first then
        table.insert(rows, 1, ui.label({maxLines = 3, text = "sxhkd was not started with the Noc-X file first, so "
            .. "these changes are ignored. Start it as: sxhkd -c " .. state.path .. " ~/.config/sxhkd/sxhkdrc"}))
    end
    table.insert(buttons, button("Refresh", function() run("list") end))
    table.insert(buttons, button("Reload sxhkd", function() run("reload", state.path) end, "outline", state.running))
    table.insert(buttons, button("Add shortcut", function()
        edit({line = -1, section = "General", keys = "", command = "", label = ""})
    end, "primary"))
end

local function editor(rows, buttons)
    local function input(key, hint)
        return ui.input({key = key .. generation, value = draft[key], flexGrow = 1, placeholder = hint,
            onChange = function(v) draft[key] = v end})
    end
    local function field(label, control, extra)
        table.insert(rows, row({ui.label({text = label, width = 98}), control, extra}))
    end
    field("Action", ui.select({options = actions, width = 430,
        selectedIndex = (table.find(actions, labels[draft.command] or "") or 1) - 1,
        onChange = function(v)
            local preset = presets[tonumber(v)]
            apps = nil
            if preset then
                draft.section, draft.label, draft.command = preset[1], preset[2], preset[3]
                draft.directional = preset[4] ~= nil
                if preset[4] then draft.keys = preset[4] end
            else
                draft.label, draft.command, draft.directional = "", "", false
            end
            generation += 1
            render()
        end}))
    field("Section", input("section", "General"))
    field("Label", input("label", "Optional description"))
    if draft.directional then
        field("Hotkey", input("keys", "super + {Left,Down,Up,Right}"))
    else
        field("Hotkey", input("keys", "super + Return"), button("Record keys", function()
            run("capture", "noc-x shortcut")
        end, "primary"))
    end
    field("Command", input("command", "Command or gtk-launch desktop-id"), button("Apps", function()
        if apps then apps = nil render() else run("apps") end
    end))
    if apps then
        local names = {"Select application"}
        for _, app in ipairs(apps) do table.insert(names, app.name) end
        field("Launch", ui.select({options = names, selectedIndex = 0, width = 410, onChange = function(i)
            local app = apps[tonumber(i)]
            if app then
                draft.command, draft.label, draft.section = "gtk-launch " .. app.id, app.name, "Applications"
                apps = nil
                generation += 1
                render()
            end
        end}))
    end
    if draft.directional then
        local function direction(layout)
            return button(layout, function() run("direction", draft.keys, draft.command, layout) end)
        end
        table.insert(rows, row({direction("Arrow keys"), direction("Vim keys")}))
    end
    local line = tostring(draft.line)
    if draft.splitCount and draft.splitCount > 1 then
        table.insert(buttons, button("Split group", function() run("split", state.path, state.revision, line) end))
    end
    if draft.line ~= -1 then
        table.insert(buttons, button(confirm and "Confirm removal" or "Remove", function()
            if confirm then run("remove", state.path, state.revision, line)
            else confirm = true render() end
        end, "destructive"))
    end
    table.insert(buttons, button("Cancel", function()
        if conflicts then conflicts, message = nil, "" else draft, message = nil, "" end
        render()
    end))
    table.insert(buttons, button(conflicts and "Replace" or "Save", function()
        run((conflicts or draft.override) and "replace" or "save", state.path, state.revision, line, draft.section,
            draft.keys, draft.command, draft.label)
    end, "primary"))
end

render = function()
    local rows, buttons = {}, {}
    if draft then editor(rows, buttons)
    elseif state then list(rows, buttons)
    else table.insert(buttons, button("Refresh", function() run("list") end)) end
    local heading = not draft and "Shortcuts" or (draft.line == -1 and "New shortcut" or "Edit shortcut")
    local title = {ui.label({text = heading, fontSize = 22, fontWeight = "bold", flexGrow = 1})}
    if not draft then
        table.insert(title, button(unbound and "Assigned" or "Unassigned", function()
            unbound = not unbound
            render()
        end))
        table.insert(title, ui.input({key = "search", width = 242, value = search, placeholder = "Search shortcuts",
            onChange = function(v) search = v render() end}))
    end
    panel.render(ui.column({flexGrow = 1, padding = 16, gap = 10}, {
        row(title),
        ui.label({text = state and state.path or "Keyboard shortcuts", maxLines = 1}),
        ui.scroll({key = draft and "editor" or (unbound and "unbound" or "list"), flexGrow = 1, gap = 8}, rows),
        ui.label({text = message, maxLines = 2}),
        ui.row({gap = 8, justify = "end"}, buttons),
    }))
end

function onOpen()
    if draft then render() else run("list") end
end
