-- Background and name of a button's row in the tabbed key config layout.
-- The screen sends Set with the button's name (Text), the menu button it also
-- works as (Secondary, may be empty), its Index within its section, and the
-- Width and Height of the row. It gets GainFocus/LoseFocus with the cursor.
local M = MapControllersMetric
local row_color = M("RowColor", color("1,1,1,0.03"))
local alt_color = M("RowAltColor", color("1,1,1,0"))
local focus_color = M("RowFocusColor", color("1,1,1,0.1"))
local base_color = row_color

return Def.ActorFrame{
	Def.Quad{
		Name = "Back",
	},
	Def.BitmapText{
		Name = "Name",
		Font = "Common Normal",
		InitCommand = function(self)
			self:horizalign(left):diffuse(M("RowTextColor", color("#ffffff")))
		end,
	},
	Def.BitmapText{
		Name = "Secondary",
		Font = "Common Normal",
		InitCommand = function(self)
			self:horizalign(left):diffuse(M("RowSecondaryTextColor", color("#888888")))
		end,
	},
	SetCommand = function(self, params)
		local w, h = params.Width, params.Height
		base_color = params.Index % 2 == 0 and row_color or alt_color
		self:GetChild("Back"):zoomto(w - 16, h):diffuse(base_color)
		-- The text grows with the row, so the theme only sets heights.
		local name = self:GetChild("Name")
		name:settext(params.Text):zoom(h * 0.026):x(-w / 2 + 16)
		local secondary = ""
		if params.Secondary ~= nil and params.Secondary ~= "" then
			secondary = "(" .. params.Secondary .. ")"
		end
		self:GetChild("Secondary"):settext(secondary):zoom(h * 0.019)
			:x(name:GetX() + name:GetZoomedWidth() + 8)
	end,
	GainFocusCommand = function(self)
		self:GetChild("Back"):stoptweening():linear(0.08):diffuse(focus_color)
	end,
	LoseFocusCommand = function(self)
		self:GetChild("Back"):stoptweening():linear(0.08):diffuse(base_color)
	end,
}
