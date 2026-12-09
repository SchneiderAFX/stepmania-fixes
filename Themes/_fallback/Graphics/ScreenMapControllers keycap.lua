-- One mapped key in the tabbed key config layout, drawn as a keycap.
-- The screen sends Set with the key's Text, whether anything is Mapped, and
-- whether the slot is Fixed (the default slot, which can't be changed).
-- It also gets GainFocus, LoseFocus, Waiting (waiting for a press),
-- MappedInput, and GainMark/LoseMark for the set list.
local M = MapControllersMetric
local cap_height = M("KeycapHeight", 16)
local max_width = M("KeycapMaxWidth", 96)
local radius = M("KeycapCornerRadius", 3)
local steps = M("CornerSteps", 5)
local ring_color = M("FocusRingColor", color("#ffffff"))
local cap_color = M("KeycapColor", color("#bdbdbd"))
local focus_color = M("KeycapFocusColor", color("#e6e6e6"))
local text_color = M("KeycapTextColor", color("#111111"))
local focus_text_color = M("KeycapFocusTextColor", text_color)
local mark_color = M("KeycapMarkColor", color("#d9a3a3"))
-- An empty slot is a dark cap, so the focus ring still reads as a border.
local empty_color = M("KeycapEmptyColor", color("#2e2e2e"))
local fixed_alpha = M("FixedSlotAlpha", 0.45)
-- The text grows with the keycap, so the theme only sets KeycapHeight.
local text_zoom = cap_height * 0.03
local pad = cap_height * 0.45
local min_width = cap_height * 1.4
local empty_width = cap_height * 2.1

local width = min_width
local mapped = nil
local marked = false
local focused = false

local function current_cap_color()
	if not mapped then return empty_color end
	if marked then return mark_color end
	return focused and focus_color or cap_color
end

local function shape(self)
	SetRoundRect(self:GetChild("Ring"), width + 4, cap_height + 4, radius > 0 and radius + 2 or 0, steps)
	SetRoundRect(self:GetChild("Shadow"), width, cap_height, radius, steps)
	SetRoundRect(self:GetChild("Cap"), width, cap_height, radius, steps)
end

local function recolor(self)
	self:GetChild("Cap"):stoptweening():diffuse(current_cap_color())
	self:GetChild("Text"):diffuse(focused and focus_text_color or text_color)
end

return Def.ActorFrame{
	Def.ActorMultiVertex{
		Name = "Ring",
		InitCommand = function(self) self:diffuse(ring_color):visible(false) end,
	},
	Def.ActorMultiVertex{
		Name = "Shadow",
		InitCommand = function(self)
			self:y(math.max(2, cap_height * 0.12)):diffuse(M("KeycapShadowColor", color("#666666")))
		end,
	},
	Def.ActorMultiVertex{
		Name = "Cap",
	},
	Def.BitmapText{
		Name = "Text",
		Font = "Common Normal",
		InitCommand = function(self)
			self:zoom(text_zoom):diffuse(text_color):maxwidth((max_width - pad * 2) / text_zoom)
		end,
	},
	Def.BitmapText{
		Name = "Empty",
		Font = "Common Normal",
		Text = "-",
		InitCommand = function(self)
			self:zoom(text_zoom * 1.2):diffuse(M("KeycapEmptyTextColor", color("#777777")))
		end,
	},
	SetCommand = function(self, params)
		-- Set comes after every key press; only recolor the cap when it changes,
		-- so the MappedInput flash isn't cut short.
		local changed = mapped ~= params.Mapped
		mapped = params.Mapped
		local text = self:GetChild("Text")
		text:settext(params.Text or "")
		if mapped then
			width = math.max(min_width, math.min(max_width, text:GetZoomedWidth() + pad * 2))
		else
			width = empty_width
		end
		shape(self)
		self:GetChild("Shadow"):visible(mapped)
		if changed then recolor(self) end
		text:visible(mapped)
		self:GetChild("Empty"):visible(not mapped)
		self:diffusealpha(params.Fixed and fixed_alpha or 1)
	end,
	GainFocusCommand = function(self)
		focused = true
		self:GetChild("Ring"):stopeffect():diffuse(ring_color):visible(true)
		recolor(self)
	end,
	LoseFocusCommand = function(self)
		focused = false
		self:GetChild("Ring"):stopeffect():visible(false)
		recolor(self)
	end,
	WaitingCommand = function(self)
		self:GetChild("Ring"):visible(true):diffuseshift():effectperiod(0.6)
			:effectcolor1(ring_color):effectcolor2(color("0.5,0.5,0.5,0.5"))
	end,
	MappedInputCommand = function(self)
		self:GetChild("Ring"):stopeffect():diffuse(ring_color)
		self:GetChild("Cap"):stoptweening():diffuse(color("#ffffff")):linear(0.3)
			:diffuse(current_cap_color())
	end,
	GainMarkCommand = function(self)
		marked = true
		recolor(self)
	end,
	LoseMarkCommand = function(self)
		marked = false
		recolor(self)
	end,
}
