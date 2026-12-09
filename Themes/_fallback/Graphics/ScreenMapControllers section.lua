-- Section title in the tabbed key config layout. The screen sends Set with
-- the Text, and the Width and Height of the row.
local M = MapControllersMetric

return Def.ActorFrame{
	Def.BitmapText{
		Name = "Title",
		Font = "Common Normal",
		InitCommand = function(self)
			self:horizalign(left):diffuse(M("SectionTextColor", color("#bbbbbb")))
		end,
	},
	Def.Quad{
		Name = "Line",
		InitCommand = function(self) self:diffuse(M("PanelLineColor", color("1,1,1,0.25"))) end,
	},
	SetCommand = function(self, params)
		local w, h = params.Width, params.Height
		-- The text grows with the row, so the theme only sets heights.
		self:GetChild("Title"):settext(params.Text):zoom(h * 0.021)
			:x(-w / 2 + 14):y(h / 2 - h * 0.4)
		self:GetChild("Line"):zoomto(w - 16, 1):y(h / 2 - 0.5)
	end,
}
