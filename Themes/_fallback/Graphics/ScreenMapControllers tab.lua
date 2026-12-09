-- A player's tab in the tabbed key config layout. The screen sends Set with
-- the Text and Width, Select/Unselect when the tab is opened or closed, and
-- GainFocus/LoseFocus when the cursor is on the tab row.
local M = MapControllersMetric
local height = M("TabHeight", 22)
local radius = M("TabCornerRadius", 4)
local steps = M("CornerSteps", 5)
local back_color = M("TabColor", color("#444444"))
local text_color = M("TabTextColor", color("#aaaaaa"))
local selected_color = M("TabSelectedColor", color("#e6e6e6"))
local selected_text_color = M("TabSelectedTextColor", color("#111111"))
-- The text grows with the tab, so the theme only sets TabHeight.
local text_zoom = height * 0.025

return Def.ActorFrame{
	Def.ActorMultiVertex{
		Name = "Ring",
		InitCommand = function(self)
			self:diffuse(M("FocusRingColor", color("#ffffff"))):visible(false)
		end,
	},
	Def.ActorMultiVertex{
		Name = "Back",
		InitCommand = function(self) self:diffuse(back_color) end,
	},
	Def.BitmapText{
		Name = "Text",
		Font = "Common Normal",
		InitCommand = function(self) self:zoom(text_zoom):diffuse(text_color) end,
	},
	SetCommand = function(self, params)
		SetRoundRect(self:GetChild("Ring"), params.Width + 4, height + 4, radius > 0 and radius + 2 or 0, steps)
		SetRoundRect(self:GetChild("Back"), params.Width, height, radius, steps)
		self:GetChild("Text"):settext(params.Text):maxwidth((params.Width - 12) / text_zoom)
	end,
	SelectCommand = function(self)
		self:GetChild("Back"):stoptweening():linear(0.1):diffuse(selected_color)
		self:GetChild("Text"):stoptweening():linear(0.1):diffuse(selected_text_color)
	end,
	UnselectCommand = function(self)
		self:GetChild("Back"):stoptweening():linear(0.1):diffuse(back_color)
		self:GetChild("Text"):stoptweening():linear(0.1):diffuse(text_color)
	end,
	GainFocusCommand = function(self)
		self:GetChild("Ring"):visible(true)
	end,
	LoseFocusCommand = function(self)
		self:GetChild("Ring"):visible(false)
	end,
}
