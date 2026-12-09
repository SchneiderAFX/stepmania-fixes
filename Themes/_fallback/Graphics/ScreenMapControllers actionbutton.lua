-- A button in the action bar of the tabbed key config layout. Its name is the
-- action (Clear, SetList, Reload, Save or Exit). The screen sends Set with
-- the Text and Width, and GainFocus/LoseFocus with the cursor.
local M = MapControllersMetric
local height = M("ButtonHeight", 24)
local radius = M("ButtonCornerRadius", 4)
local steps = M("CornerSteps", 5)
-- The text grows with the button, so the theme only sets ButtonHeight.
local text_zoom = height * 0.021

local back_color, focus_color, text_color

return Def.ActorFrame{
	Def.ActorMultiVertex{
		Name = "Ring",
		InitCommand = function(self)
			self:diffuse(M("FocusRingColor", color("#ffffff"))):visible(false)
		end,
	},
	Def.ActorMultiVertex{
		Name = "Back",
	},
	Def.BitmapText{
		Name = "Text",
		Font = "Common Normal",
		InitCommand = function(self) self:zoom(text_zoom) end,
	},
	SetCommand = function(self, params)
		-- Save is the main button, like the default button of a dialog.
		if self:GetName() == "Save" then
			back_color = M("ButtonPrimaryColor", color("#e6e6e6"))
			focus_color = M("ButtonPrimaryFocusColor", color("#ffffff"))
			text_color = M("ButtonPrimaryTextColor", color("#111111"))
		else
			back_color = M("ButtonColor", color("#444444"))
			focus_color = M("ButtonFocusColor", color("#5a5a5a"))
			text_color = M("ButtonTextColor", color("#ffffff"))
		end
		SetRoundRect(self:GetChild("Ring"), params.Width + 4, height + 4, radius > 0 and radius + 2 or 0, steps)
		SetRoundRect(self:GetChild("Back"), params.Width, height, radius, steps)
		self:GetChild("Back"):diffuse(back_color)
		self:GetChild("Text"):settext(params.Text):diffuse(text_color)
			:maxwidth((params.Width - 14) / text_zoom)
	end,
	GainFocusCommand = function(self)
		self:GetChild("Ring"):visible(true)
		self:GetChild("Back"):stoptweening():linear(0.08):diffuse(focus_color)
	end,
	LoseFocusCommand = function(self)
		self:GetChild("Ring"):visible(false)
		self:GetChild("Back"):stoptweening():linear(0.08):diffuse(back_color)
	end,
}
