-- Helpers for the graphics of the tabbed ScreenMapControllers layout.

-- Reads a metric of the screen that is loading the graphic, or of
-- ScreenMapControllers, with a default for themes that don't have it.
function MapControllersMetric(name, default)
	local screen = Var "LoadingScreen"
	if not screen or screen == "" then screen = "ScreenMapControllers" end
	if THEME:HasMetric(screen, name) then
		return THEME:GetMetric(screen, name)
	end
	return default
end

-- Vertices for a rectangle with rounded or cut corners, centered on 0,0, for
-- an ActorMultiVertex drawn with DrawMode_Fan.
-- radius: size of the corners; 0 gives square corners.
-- steps: segments per corner; 1 cuts the corners diagonally, more rounds
--   them (default 5).
-- top, bottom: optional colors for a vertical gradient. Without them the
--   vertices are white, so the actor's diffuse gives the color.
function RoundRectVertices(width, height, radius, steps, top, bottom)
	local r = math.max(0, math.min(radius or 0, width / 2, height / 2))
	steps = math.max(1, steps or 5)
	if r == 0 then steps = 1 end
	top = top or {1, 1, 1, 1}
	bottom = bottom or top
	local function color_at(y)
		local t = (y + height / 2) / height
		local c = {}
		for i = 1, 4 do c[i] = top[i] + (bottom[i] - top[i]) * t end
		return c
	end
	local verts = {{{0, 0, 0}, color_at(0)}}
	-- Corner centers, with the angle each corner starts at (y points down).
	local corners = {
		{ width / 2 - r,  height / 2 - r,   0},
		{-width / 2 + r,  height / 2 - r,  90},
		{-width / 2 + r, -height / 2 + r, 180},
		{ width / 2 - r, -height / 2 + r, 270},
	}
	for _, corner in ipairs(corners) do
		for i = 0, steps do
			local a = math.rad(corner[3] + 90 * i / steps)
			local x, y = corner[1] + r * math.cos(a), corner[2] + r * math.sin(a)
			verts[#verts + 1] = {{x, y, 0}, color_at(y)}
		end
	end
	-- Close the fan.
	verts[#verts + 1] = {{verts[2][1][1], verts[2][1][2], 0}, verts[2][2]}
	return verts
end

-- Shapes an ActorMultiVertex as a rectangle with rounded or cut corners.
-- See RoundRectVertices for the arguments.
function SetRoundRect(amv, width, height, radius, steps, top, bottom)
	amv:SetVertices(RoundRectVertices(width, height, radius, steps, top, bottom))
	amv:SetDrawState{Mode = "DrawMode_Fan", First = 1, Num = -1}
end
