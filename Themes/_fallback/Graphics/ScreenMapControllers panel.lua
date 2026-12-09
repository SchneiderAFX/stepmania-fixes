-- Background of the tabbed key config layout. The screen sends Set with the
-- panel's Width and Height, and the heights of its TabBar and ActionBar.
local M = MapControllersMetric
local radius = M("PanelCornerRadius", 6)
local steps = M("CornerSteps", 5)
local top_color = M("PanelColor", color("0,0,0,0.6"))
local bottom_color = M("PanelBottomColor", top_color)
local border_width = M("PanelBorderWidth", 0)
local line_color = M("PanelLineColor", color("1,1,1,0.25"))

return Def.ActorFrame{
	Def.ActorMultiVertex{
		Name = "Border",
		InitCommand = function(self)
			self:diffuse(M("PanelBorderColor", color("0,0,0,0"))):visible(border_width > 0)
		end,
	},
	Def.ActorMultiVertex{
		Name = "Back",
	},
	Def.Quad{
		Name = "TabLine",
		InitCommand = function(self) self:diffuse(line_color) end,
	},
	Def.Quad{
		Name = "ActionLine",
		InitCommand = function(self) self:diffuse(line_color) end,
	},
	Def.BitmapText{
		Name = "Hint",
		Font = "Common Normal",
		Text = THEME:GetString("ScreenMapControllers", "TabHint"),
		InitCommand = function(self)
			self:horizalign(right):zoom(0.5):diffuse(M("HintColor", color("#aaaaaa")))
		end,
	},
	SetCommand = function(self, params)
		local w, h = params.Width, params.Height
		SetRoundRect(self:GetChild("Border"), w + border_width * 2, h + border_width * 2,
			radius > 0 and radius + border_width or 0, steps)
		SetRoundRect(self:GetChild("Back"), w, h, radius, steps, top_color, bottom_color)
		self:GetChild("TabLine"):zoomto(w - 16, 1):y(-h / 2 + params.TabBarHeight)
		self:GetChild("ActionLine"):zoomto(w - 16, 1):y(h / 2 - params.ActionBarHeight)
		self:GetChild("Hint"):x(w / 2 - 16)
			:y(-h / 2 + params.TabBarHeight / 2 + M("TabY", -10))
	end,
	OnCommand = function(self)
		self:diffusealpha(0):linear(0.2):diffusealpha(1)
	end,
	OffCommand = function(self)
		self:stoptweening():linear(0.2):diffusealpha(0)
	end,
}
