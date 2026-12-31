data:extend{{type="custom-input",name="fcc-open",key_sequence="CONTROL + SHIFT + F",consuming="none"}}
-- Only devices whose output sections are controlled by the blueprint can
-- serve as static labels or clock supplies. Scripted sensors share the type.
data:extend{{type="mod-data",name="factorycc-constant-signals",data={["constant-combinator"]=true}}}
data:extend{{type="sprite",name="fcc-logo",filename="__factorycc__/thumbnail.png",
  size=144,scale=32/144,flags={"gui-icon"}}}
local file="__factorycc__/graphics/graph.png"
data:extend{{type="custom-input",name="fcc-pan-start",key_sequence="mouse-button-2",consuming="none"}}
for kind=0,31 do
  for mask=1,18 do
    data:extend{{type="sprite",name="fcc-wire-"..kind.."-"..mask,filename=file,
      width=16,height=16,x=mask*16,y=kind*16,flags={"gui-icon"},priority="extra-high-no-scale"}}
  end
end
for index=0,63 do
  data:extend{{type="sprite",name="fcc-cross-"..index,filename=file,width=16,height=16,
    x=index%16*16,y=512+math.floor(index/16)*16,flags={"gui-icon"},priority="extra-high-no-scale"}}
end
local styles=data.raw["gui-style"].default
local function surface(i)
  return {base={filename=file,position={i*17,592},corner_size=8}}
end
for i,key in ipairs{"canvas","middle","end","start"} do
  styles["fcc_"..key]={type="frame_style",parent="frame",graphical_set=surface(i-1),
    padding=0,vertical_flow_style={type="vertical_flow_style",vertical_spacing=0}}
end
local function button(key,normal,hover)
  styles[key]={type="button_style",parent="button",height=30,minimal_width=28,padding=0,
    left_padding=8,right_padding=8,clicked_vertical_offset=0,
    default_graphical_set=surface(normal),hovered_graphical_set=surface(hover),clicked_graphical_set=surface(6),
    selected_graphical_set=surface(6),selected_hovered_graphical_set=surface(5),selected_clicked_graphical_set=surface(6),
    disabled_graphical_set=surface(7),disabled_font_color={0.45,0.52,0.56},
    default_font_color={0.90,0.94,0.97},hovered_font_color={1,1,1},clicked_font_color={1,1,1},
    selected_font_color={0.72,0.95,1},selected_hovered_font_color={1,1,1},selected_clicked_font_color={1,1,1}}
end
button("fcc_action",7,4)
button("fcc_recipe",4,5)
button("fcc_import",6,5)
