local state, message, busy, generation = nil, "", false, 0
local targets, newName, newOutput, confirm = {}, "", "", nil
local render

local function run(action, value)
    if busy then return end
    busy, message = true, "Reading bspwm…"
    render()
    local function finished(result)
        busy = false
        local data = noctalia.json.decode(result.stdout or "")
        if not data or data.error then
            message = data and data.error or "Cannot read bspwm. Check that bspc is installed."
        else
            state = data
            targets, newName, newOutput, confirm = {}, "", data.outputs[1], nil
            generation += 1
            message = data.warning ~= "" and data.warning or (action == "list" and "" or "Saved")
        end
        render()
    end
    local argv = {"python3", noctalia.pluginDir() .. "/bspwm_config.py", action, noctalia.pluginDataDir()}
    if value ~= nil then table.insert(argv, noctalia.json.encode(value)) end
    if not noctalia.runAsync(argv, finished, 20000) then finished({}) end
end

local function button(text, fn, variant, enabled)
    return ui.button({text = text, variant = variant or "outline", enabled = not busy and enabled ~= false, onClick = fn})
end

local function selectValue(options, value, fn)
    return ui.select({options = options, selectedIndex = (table.find(options, value) or 1) - 1, width = 188,
        onChange = function(i) fn(options[tonumber(i) + 1]) render() end})
end

local function row(items)
    return ui.row({align = "center", gap = 10}, items)
end

local function label(text)
    return ui.label({text = text, flexGrow = 1})
end

local function workspaces(rows, buttons)
    table.insert(rows, row({label("Workspace"), ui.label({text = "Monitor", width = 375})}))
    for _, desk in ipairs(state.desktops) do
        local name = desk.workspace
        table.insert(rows, row({
            ui.input({key = tostring(desk.id) .. "-" .. generation, value = name, flexGrow = 1,
                onChange = function(v) desk.draft = v end}),
            selectValue(state.outputs, targets[name] or desk.output, function(v) targets[name] = v end),
            button("Rename", function()
                if desk.draft and desk.draft ~= name then
                    run("edit", {id = desk.id, workspace = name, name = desk.draft})
                end
            end),
            button(confirm == desk.id and "Confirm" or "Remove", function()
                if confirm == desk.id then run("edit", {id = desk.id, workspace = name})
                else confirm = desk.id render() end
            end, "destructive", desk.empty),
        }))
    end
    table.insert(rows, ui.label({text = "New workspace", fontWeight = "bold"}))
    table.insert(rows, row({
        ui.input({key = "new" .. generation, placeholder = "Name or number", flexGrow = 1,
            value = newName, onChange = function(v) newName = v end}),
        selectValue(state.outputs, newOutput, function(v) newOutput = v end),
        button("Add workspace", function() run("add", {workspace = newName, output = newOutput}) end),
    }))
    if state.saved then
        table.insert(buttons, button("Forget placement", function() run("forget") end))
    end
    table.insert(buttons, button("Save placement", function()
        local changes = {}
        for _, desk in ipairs(state.desktops) do
            table.insert(changes, {workspace = desk.workspace, output = targets[desk.workspace] or desk.output})
        end
        run("place", changes)
    end, "primary"))
end

render = function()
    local rows, buttons = {}, {button("Refresh", function() run("list") end)}
    if state then
        table.insert(rows, row({label("Prevent screen blanking"), ui.toggle({checked = state.values.prevent_blanking,
            enabled = not busy, onChange = function(v) run("blanking", v == "true") end})}))
        workspaces(rows, buttons)
    end
    panel.render(ui.column({flexGrow = 1, padding = 16, gap = 10}, {
        ui.label({text = "bspwm", fontSize = 22, fontWeight = "bold"}),
        ui.label({text = "Saved changes are restored when this plugin starts. Gaps, borders, rules and focus "
            .. "settings are in System Settings.", maxLines = 2}),
        ui.scroll({key = "workspaces", flexGrow = 1, gap = 8}, rows),
        ui.label({text = message, maxLines = 2}),
        ui.row({justify = "end", gap = 8}, buttons),
    }))
end

function onOpen()
    run("list")
end
