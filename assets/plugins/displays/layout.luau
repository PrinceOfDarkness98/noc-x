local layout = {}

function layout.size(output)
    local width, height = string.match(output.mode, "(%d+)x(%d+)")
    width, height = tonumber(width) or 1280, tonumber(height) or 720
    local scale = output.scale or 1
    width, height = math.round(width * scale), math.round(height * scale)
    if output.rotation == "left" or output.rotation == "right" then return height, width end
    return width, height
end

function layout.normalize(outputs)
    local left, top = math.huge, math.huge
    for _, o in ipairs(outputs) do
        if o.enabled then
            left, top = math.min(left, o.x), math.min(top, o.y)
        end
    end
    for _, o in ipairs(outputs) do
        if o.enabled then o.x, o.y = o.x - left, o.y - top end
    end
end

function layout.extend(outputs)
    local x = 0
    for _, o in ipairs(outputs) do
        if o.enabled then
            o.xInvalid, o.yInvalid = nil, nil
            o.x, o.y = x, 0
            x += layout.size(o)
        end
    end
end

function layout.resize(outputs, output, change)
    local oldW, oldH = layout.size(output)
    change()
    local w, h = layout.size(output)
    for _, other in ipairs(outputs) do
        if not other.enabled or other == output then continue end
        if other.x >= output.x + oldW then other.x += w - oldW end
        if other.y >= output.y + oldH then other.y += h - oldH end
    end
    layout.normalize(outputs)
end

local function align(value, start, length, otherLength, tolerance)
    local best = math.clamp(value, start - length + 1, start + otherLength - 1)
    for _, edge in ipairs({start, start + otherLength - length, start + (otherLength - length) / 2}) do
        if math.abs(value - edge) <= tolerance then
            best, tolerance = edge, math.abs(value - edge)
        end
    end
    return math.round(best)
end

function layout.move(outputs, output, dx, dy, scale)
    local w, h = layout.size(output)
    local x, y = output.x + dx / scale, output.y + dy / scale
    local best, bestX, bestY = math.huge, output.x, output.y
    local function candidate(cx, cy)
        local distance = ((cx - x) / w)^2 + ((cy - y) / h)^2
        if distance >= best then return end
        for _, other in ipairs(outputs) do
            if not other.enabled or other == output then continue end
            local ow, oh = layout.size(other)
            if cx < other.x + ow and other.x < cx + w and cy < other.y + oh and other.y < cy + h then return end
        end
        best, bestX, bestY = distance, cx, cy
    end
    for _, other in ipairs(outputs) do
        if not other.enabled or other == output then continue end
        local ow, oh = layout.size(other)
        local ax = align(x, other.x, w, ow, 12 / scale)
        local ay = align(y, other.y, h, oh, 12 / scale)
        for _, row in ipairs({ay, other.y, other.y + oh - h}) do
            candidate(other.x - w, row)
            candidate(other.x + ow, row)
        end
        for _, col in ipairs({ax, other.x, other.x + ow - w}) do
            candidate(col, other.y - h)
            candidate(col, other.y + oh)
        end
    end
    output.xInvalid, output.yInvalid = nil, nil
    output.x, output.y = bestX, bestY
    layout.normalize(outputs)
end

return layout
