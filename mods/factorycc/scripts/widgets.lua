local Locale=require("scripts.locale")
return Locale.view(function(tr)
  local GOLD={1,0.79,0.4}
  local BLUE={0.55,0.84,1}
  local GREEN={0.58,0.92,0.64}
  local DIM={0.76,0.78,0.81}
  local function row(parent)
    local r=parent.add{type="flow",direction="horizontal"}
    r.style.vertical_align="center"
    r.style.horizontal_spacing=8
    return r
  end
  local function col(parent)
    local c=parent.add{type="flow",direction="vertical"}
    c.style.vertical_spacing=6
    return c
  end
  local function fill(parent)
    local f=parent.add{type="empty-widget"}
    f.style.horizontally_stretchable=true
    return f
  end
  local function label(parent,text,color,width)
    local l=parent.add{type="label",caption=text}
    if color then l.style.font_color=color end
    if width then l.style.width=width l.style.single_line=false end
    return l
  end
  local function button(parent,caption,action,id,tooltip,style)
    local b=parent.add{type="button",caption=caption,style=style or "fcc_action",
      tags={fcc=action,id=id},tooltip=tooltip}
    b.style.minimal_width=32
    return b
  end
  local function number(n)
    if n==0 or n%1==0 then return tostring(n) end
    if math.abs(n)<0.001 then return ("%.2g"):format(n) end
    return (("%.3f"):format(n):gsub("0+$",""):gsub("%.$",""))
  end
  local function count(n,zh,one,many)
    return number(n)..tr(zh," "..(n==1 and one or many or one.."s"))
  end
  local function proto(kind,n) return prototypes[kind] and prototypes[kind][n] end
  local function icon(kind,n)
    if proto(kind,n) then return "["..kind.."="..n.."]" end
    return ""
  end
  local function title(kind,n,temp)
    if (kind=="fluid" or kind=="item") and not proto(kind,n) then
      local base,suffix=n:match("^(.*)|([^|]+)$")
      if base and tonumber(suffix) and prototypes.fluid[base] then
        kind,n,temp="fluid",base,tonumber(suffix)
      end
    end
    if kind=="entity" and n=="custom-electric-power" then return tr("发电功率","Power output") end
    if kind=="entity" and n=="custom-silo-part" then return tr("井内火箭组件","Rocket parts in silo") end
    if kind=="entity" and n=="custom-silo-rocket" then return tr("井内整箭","Ready rockets") end
    if kind=="entity" and n:match("^custom%-research%-%d+$") then
      return tr("研究点（基础周期 ","Research points (base cycle ")..number(tonumber(n:match("%d+$"))/60)..tr(" 秒）"," s)")
    end
    if kind=="recipe" and n:match("^impostor%-research%-") then return tr("科技研究","Research") end
    if kind=="recipe" and n=="impostor-electricity" then return tr("蒸汽发电","Steam power") end
    if kind=="recipe" and n:match("^impostor%-boil%-") then return tr("锅炉产汽","Steam production") end
    local p=proto(kind,n)
    return {"",icon(kind,n).."  ",p and p.localised_name or n,temp and "  "..temp.." °C" or ""}
  end
  local function box(parent,width)
    local f=parent.add{type="frame",direction="vertical",style="fcc_middle"}
    f.style.width=width
    f.style.padding=10

    return f
  end
  local function service_rate(k,q)
    if k=="custom-electric-power" then return number(q/1e6).." MW" end
    if k:match("^custom%-research%-") then return number(q)..tr(" 点/s"," pts/s") end
    return number(q).." /s"
  end
  return {count=count,row=row,col=col,fill=fill,label=label,button=button,number=number,proto=proto,icon=icon,title=title,service_rate=service_rate,
    box=box,GOLD=GOLD,BLUE=BLUE,GREEN=GREEN,DIM=DIM}
end)
