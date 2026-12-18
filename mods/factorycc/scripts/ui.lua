local Nav=require("scripts.navigation")
local U={}
local Bench=require("scripts.workbench")
local Client=require("scripts.client")
local Build=require("scripts.build")
local W=require("scripts.widgets")
local GOLD,BLUE,GREEN,DIM=W.GOLD,W.BLUE,W.GREEN,W.DIM
local row,col,fill,label,button=W.row,W.col,W.fill,W.label,W.button
local number,proto,icon,title,box=W.number,W.proto,W.icon,W.title,W.box
local function rate(s,n,id)
  local net=s.g.nets[id]
  if net and net.kind=="entity" then return W.service_rate(net.name,n) end
  return number(n*(s.minute and 60 or 1))..(s.minute and " /min" or " /s")
end
local function net_hint(s,p)
  local n=s.g.nets[p.net]
  return {"",title(n.kind,n.name,n.temperature),"\n",p.role,"   ",rate(s,p.amount,p.net),"\n供应工序 ",#n.sources,"   消耗工序 ",#n.sinks,"\n点击查看物料网络"}
end
local function line_button(parent,l,width)
  local text={"",("#%02d    "):format(l.id),title("recipe",l.recipe)}
  local b=button(parent,text,"line",l.id,{"",title("recipe",l.recipe),"\n",title("entity",l.machine)," × ",l.count,"\n查看设备和端口"})
  b.style.width=width
  b.style.horizontal_align="left"
  return b
end
local Graph=require("scripts.graph")
local roles={input="外部输入",goal="目标输出",surplus="副产物",shared="共享物料"}
local function port_rate(s,b)
  return rate(s,b.target or b.amount,b.net)
end
local function difference(s,b)
  if b.target==nil then return b.role=="goal" and "计划产量" or nil end
  local delta=b.target-b.amount
  if math.abs(delta)<1e-8 then return "计划满足" end
  return (delta>0 and "缺 " or "超 ")..rate(s,math.abs(delta),b.net)
end
-- At small scales reduce the content, not the game's global font or UI scale.
local function reduced(parent,s,n,cell)
  local b=n.boundary
  local l=s.g.lines[n.id]
  local net=b and s.g.nets[b.net]
  local kind=b and net.kind or "recipe"
  local key=b and net.name or l.recipe
  local name=title(kind,key,net and net.temperature)
  local text=b and {"",roles[b.role],"    ",name,"\n",port_rate(s,b),"\n",difference(s,b) or ""}
    or {"",name,"\n",title("entity",l.machine)," × ",l.count,"\n点击查看机器组"}
  local action,id=b and "net" or "line",b and b.net or l.id
  local w,h=cell*n.w,cell*n.h
  local skin=b and (b.role=="input" and "start" or b.role=="goal" and "end" or "middle") or "middle"
  local panel=parent.add{type="frame",style="fcc_"..skin,direction="vertical",name="mini"..n.id}
  panel.style.size={w,h}
  local pad=cell<=8 and 1 or 4
  panel.style.padding=pad
  panel.style.horizontal_align="center"
  panel.style.vertical_align="center"
  w=w-2*pad
  local function compact_button(caption,act,index,style)
    local button_element=button(panel,caption,act,index,text,style)
    button_element.style.size={w,24}
    button_element.style.font="default-small-semibold"
    button_element.style.left_padding=2
    button_element.style.right_padding=2
  end
  if cell<=8 then
    local pic=proto(kind,key) and kind.."/"..key or "utility/questionmark"
    local item=panel.add{type="sprite-button",style="slot_button",sprite=pic,tooltip=text,
      tags={fcc=action,id=id},number=cell>=4 and l and l.count or nil}
    local size=math.min(w,h-2*pad,44)
    item.style.size={size,size}
    return
  end
  compact_button(name,action,id,"fcc_recipe")
  if b then
    local tag=label(panel,roles[b.role],b.role=="input" and BLUE or GREEN)
    tag.style.font="default-small"
    compact_button(port_rate(s,b),action,id)
  else
    compact_button({"",icon("entity",l.machine)," × ",l.count,"   ◎"},"focus",l.id)
    local p=l.outputs[1]
    if p then
      local product=s.g.nets[p.net]
      compact_button(icon(product.kind,product.name).." "..rate(s,p.amount,p.net),"net",p.net)
    end
  end
end
local function boundary_node(parent,s,n,cell)
  local b=n.boundary
  local net=s.g.nets[b.net]
  local kind=b.role=="input" and "start" or (b.role=="goal" and "end" or "middle")
  local color=b.role=="input" and BLUE or (b.role=="goal" and GREEN or GOLD)
  local box=parent.add{type="frame",direction="vertical",style="fcc_"..kind,name="port"..b.id}
  box.style.size={cell*n.w,cell*n.h}
  box.style.padding=8
  local c=col(box)
  c.style.vertical_spacing=2
  local w=n.w*cell-16
  local tag=label(c,roles[b.role],color)
  tag.style.height=cell+3
  local text=title(net.kind,net.name,net.temperature)
  local hint={"",text,"\n",roles[b.role],"    ",port_rate(s,b)}
  if b.target then hint[#hint+1]="\n计划产量    "..rate(s,b.amount,b.net) end
  local btn=button(c,text,"net",net.id,hint,"fcc_recipe")
  btn.style.width=w
  btn.style.horizontal_align="left"
  local amount=label(c,port_rate(s,b),color)
  amount.style.height=cell+4
  if cell>16 then
    tag.style.font="default-large"
    amount.style.font="heading-2"
    btn.style.height=cell*2
    btn.style.font="default-large-semibold"
    c.style.vertical_spacing=math.floor(cell/4)
  end
  amount.style.width=w
  amount.tooltip=hint
  local msg=difference(s,b)
  if msg then
    local d=label(c,msg,b.target and b.target>b.amount+1e-8 and {1,0.57,0.44} or DIM)
    d.style.height=cell+2
    d.style.width=w
    d.tooltip=hint
  end
end
local function node(parent,s,n,model,cell)
  if cell<16 then return reduced(parent,s,n,cell) end
  if n.boundary then return boundary_node(parent,s,n,cell) end
  local l=s.g.lines[n.id]
  local kind=#n.out==0 and "end" or (#n.ins==0 and "start" or "middle")
  local panel=parent.add{type="frame",style="fcc_"..kind,direction="vertical",name="group"..l.id}
  panel.style.size={cell*n.w,cell*n.h}
  panel.style.padding=8
  local w=cell*n.w-16
  local c=col(panel)
  c.style.vertical_spacing=3
  local hint={"",title("recipe",l.recipe),"\n",title("entity",l.machine)," × ",l.count,"\n点击查看输入、输出和设备配置"}
  local b=button(c,title("recipe",l.recipe),"line",l.id,hint,"fcc_recipe")
  b.style.width=w
  b.style.horizontal_align="left"
  b.toggled=model.focus==l.id
  local machine=row(c)
  local m=label(machine,title("entity",l.machine),DIM)
  m.style.width=w-52
  m.style.single_line=true
  m.tooltip=hint
  local count=label(machine,"× "..l.count,GOLD)
  count.style.width=44
  count.style.horizontal_align="right"
  count.style.height=26
  local foot=row(c)
  foot.style.horizontal_spacing=4
  if #l.outputs>0 then
    local p=l.outputs[1]
    local net=s.g.nets[p.net]
    local caption=icon(net.kind,net.name).."  "..rate(s,p.amount,p.net)
    if #l.outputs>1 then caption=caption.."   +"..(#l.outputs-1) end
    local out=button(foot,caption,"net",net.id,net_hint(s,p))
    out.style.width=w-40
    out.style.horizontal_align="left"
  else
    label(foot,"仅消耗原料",DIM,w-40)
  end
  local local_view=button(foot,"◎","focus",l.id,"只看该机器组和直接上下游")
  local_view.style.width=36
  if cell>16 then
    local font=cell>=24 and "heading-2" or "default-large-semibold"
    b.style.font=font
    b.style.height=cell*2
    m.style.font="default-large"
    count.style.font=font
    count.style.height=cell*2-4
    c.style.vertical_spacing=cell-19
    for _,element in pairs(foot.children) do
      if element.type=="button" then element.style.height=cell*2-4 element.style.font="default-large" end
    end
  end
end

local function batch_flow(g,v)
  local n=g.nets[v.net]
  local guaranteed=math.min(v.take,v.minimum)
  local delta=v.give-v.take
  local change=(delta<0 and "净耗 " or delta>0 and "净增 " or "净变动 ")..number(math.abs(delta))
  local variable=v.minimum<v.give-1e-8
  local output=(variable and "期望产出 " or "产出 ")..number(v.give)
  return {"",title(n.kind,n.name,n.temperature),"   投入 "..number(v.take).."   "..output,
    "\n"..(variable and "保证返还 " or "返还 ")..number(guaranteed).."   "..(variable and "期望" or "")..change}
end
local function edge_hint(g,model,e)
  local function endpoint(id)
    if g.lines[id] then return title("recipe",g.lines[id].recipe) end
    local b=model.nodes[id].boundary
    return roles[b.role]
  end
  local text={"",endpoint(e.a),"  →  ",endpoint(e.b)}
  local loop=e.a==e.b and g.lines[e.a] and g.lines[e.a].returns
  if loop and #loop>0 then
    text[#text+1]="\n工序内回流 · 每批基础配方，未计生产力加成"
    for i,v in ipairs(loop) do
      if i>7 then text[#text+1]="\n…" break end
      text[#text+1]="\n"
      text[#text+1]=batch_flow(g,v)
    end
    return text
  end
  for i,id in ipairs(e.nets) do
    if i>7 then text[#text+1]="\n…" break end
    local n=g.nets[id]
    text[#text+1]="\n"
    text[#text+1]=title(n.kind,n.name,n.temperature)
  end
  if e.shared then text[#text+1]="\n多个供应组，箭头仅表示可能的依赖" end
  if e.feedback then text[#text+1]="\n回流到上游工序" end
  return text
end
local function overview(parent,s,w,h,model)
  local function space(p,pixels)
    if pixels>0 then p.add{type="empty-widget"}.style.height=pixels end
  end
  local cell=s.viewport.cell
  parent.style.vertical_spacing=0
  space(parent,math.max(0,math.floor((h-model.height*cell)/2)))
  local sheet=row(parent)
  sheet.style.horizontal_spacing=0
  sheet.style.vertical_align="top"
  local margin=math.max(0,math.floor((w-cell*model.width)/2))
  local anchor,nearest,x=nil,math.huge,0
  local tips={}
  if margin>0 then sheet.add{type="empty-widget"}.style.width=margin end
  for _,strip in ipairs(model.strips) do
    local stack=col(sheet)
    stack.style.vertical_spacing=0
    stack.style.width=strip.width*cell
    local prev=0
    local entries={}
    for _,n in ipairs(strip.nodes or {}) do entries[#entries+1]={at=n.y,n=n} end
    -- Draw a whole straight run with one stretched sprite. Keep crossings,
    -- corners and arrowheads separate so every hit still identifies its net.
    for y,t in pairs(strip.tiles) do
      local last=strip.tiles[y-1]
      if t.mask~=10 or not last or last.mask~=10 or last.edge~=t.edge then
        local stop=y+1
        if t.mask==10 then
          while strip.tiles[stop] and strip.tiles[stop].mask==10 and strip.tiles[stop].edge==t.edge do
            stop=stop+1
          end
        end
        entries[#entries+1]={at=y,t=t,stop=stop}
      end
    end
    table.sort(entries,function(a,b) return a.at<b.at end)
    for _,entry in ipairs(entries) do
      local y=entry.at
      space(stack,(y-prev)*cell)
      if entry.n then
        node(stack,s,entry.n,model,cell)
        -- Native scroll panes only expose scroll-to-element. On return from
        -- panning, keep the nearest group inside the interactive viewport.
        if not s.pan and (s.x>0 or s.y>0) then
          local dx=(x+strip.width/2)*cell-(s.x+w/2)
          local dy=(y+entry.n.h/2)*cell-(s.y+h/2)
          local distance=dx*dx+dy*dy
          if distance<nearest then
            local key=cell<16 and "mini" or (entry.n.boundary and "port" or "group")
            anchor=stack[key..entry.n.id]
            nearest=distance
          end
        end
        prev=y+entry.n.h
      else
        local t=entry.t
        local e=t.edge
        local name=t.cross and "fcc-cross-"..t.cross or "fcc-wire-"..e.color.."-"..t.symbol
        tips[e]=tips[e] or edge_hint(s.g,model,e)
        local wire=stack.add{type="sprite",sprite=name,tooltip=tips[e],
          tags={fcc="net",id=e.nets[1],source=e.a,target=e.b,arrow=t.arrow}}
        wire.style.size={cell*strip.width,cell*(entry.stop-y)}
        wire.style.stretch_image_to_widget_size=true
        prev=entry.stop
      end
    end
    space(stack,(model.height-prev)*cell)
    x=x+strip.width
  end
  return anchor
end
local function port_list(parent,s,ports,w,heading,color)
  local panel=box(parent,w)
  label(panel,heading,color)
  if #ports==0 then label(panel,"无物品或流体",DIM) end
  for _,p in ipairs(ports) do
    local n=s.g.nets[p.net]
    local b=button(panel,title(n.kind,n.name,n.temperature),"net",n.id,net_hint(s,p))
    b.style.width=w-26
    b.style.horizontal_align="left"
    label(panel,p.role.."   "..rate(s,p.amount,p.net),color)
  end
end
local function modules(parent,ms,w)
  for _,m in ipairs(ms) do
    label(parent,{"",title("item",m.name)," × ",m.amount,m.quality~="normal" and "  "..m.quality or ""},nil,w)
  end
end
local function devices(parent,s,w)
  local l=s.g.lines[s.line]
  local top=row(parent)
  label(top,{"","机器组 #",l.id,"    ",title("recipe",l.recipe)},GOLD,w-206)
  fill(top)
  button(top,"上下游","focus",l.id,"只看该机器组和直接上下游")
  button(top,"‹","prev_line",nil,"上一道工序").enabled=l.id>1
  button(top,"›","next_line",nil,"下一道工序").enabled=l.id<#s.g.lines
  local r=row(parent)
  r.style.vertical_align="top"
  local side=math.floor((w-82)*0.285)
  local mid=w-82-2*side
  port_list(r,s,l.inputs,side,"输入  ·  工序合计",BLUE)
  label(r,"→",BLUE)
  local c=box(r,mid)
  local cw=mid-28
  label(c,{"",title("entity",l.machine),"  × ",l.count},GOLD,cw)
  label(c,{"","等效 "..number(l.amount).." 台    ",proto("quality",l.quality) and title("quality",l.quality) or l.quality},DIM,cw)
  local cols=math.max(1,math.floor(cw/44))
  local grid=c.add{type="table",column_count=cols}
  grid.style.horizontal_spacing=3
  local start=(s.unitpage-1)*24+1
  for k=start,math.min(start+23,l.count) do
    local sprite=proto("entity",l.machine) and "entity/"..l.machine or "utility/questionmark"
    local b=grid.add{type="sprite-button",sprite=sprite,number=k,style="slot_button",tags={fcc="unit",id=k},
      tooltip={"",title("entity",l.machine),"  #",k,"\n",l.path,":",k}}
    b.toggled=k==s.unit
  end
  if l.count>24 then
    local nav=row(c)
    button(nav,"‹","units_prev").enabled=s.unitpage>1
    label(nav,s.unitpage.." / "..math.ceil(l.count/24),DIM)
    button(nav,"›","units_next").enabled=s.unitpage*24<l.count
  end
  c.add{type="line"}
  label(c,"设备 #"..s.unit,GOLD,cw)
  if #l.modules>0 then modules(c,l.modules,cw) else label(c,"未配置插件",DIM) end
  if l.fuel and l.fuel.name then label(c,"燃料  "..l.fuel.name,nil,cw) end
  if l.beacon then
    label(c,{"",title("entity",l.beacon.name),"   ",l.beacon.quality},nil,cw)
    label(c,"FP 基准 "..number(l.beacon.amount).." 座/台，实际覆盖见编译报告",DIM,cw)
    if l.beacon.per then label(c,"FP 估算用电按每台 "..number(l.beacon.per).." 座分摊",DIM,cw) end
    modules(c,l.beacon.modules,cw)
  end
  if l.returns and #l.returns>0 then
    label(c,"工序内回流 · 每批基础配方",GOLD,cw)
    for _,v in ipairs(l.returns) do label(c,batch_flow(s.g,v),nil,cw) end
    label(c,"未计生产力加成。一次投料见编译结果。",DIM,cw)
  end
  label(r,"→",GREEN)
  port_list(r,s,l.outputs,side,"输出  ·  工序合计",GREEN)
  label(parent,"每个图标代表一台规划设备。编号用于查看配置，Planner 未分配单机流量。",DIM,w-8)
end
local function endpoints(parent,s,list,w,heading,color)
  local c=box(parent,w)
  label(c,heading,color)
  if #list==0 then label(c,"无对应工序",DIM) end
  for _,p in ipairs(list) do
    line_button(c,s.g.lines[p.line],w-26)
    label(c,p.role.."   "..rate(s,p.amount,p.net),color)
  end
end
local function network(parent,s,w)
  local n=s.g.nets[s.net]
  local top=row(parent)
  label(top,{"","物料网络    ",title(n.kind,n.name,n.temperature)},GOLD,w-210)
  fill(top)
  button(top,"‹","prev_net",nil,"上一种物料").enabled=n.id>1
  label(top,n.id.." / "..#s.g.nets,DIM)
  button(top,"›","next_net",nil,"下一种物料").enabled=n.id<#s.g.nets
  local r=row(parent)
  r.style.vertical_align="top"
  local side=math.floor((w-82)*0.34)
  local mid=w-82-2*side
  endpoints(r,s,n.sources,side,"供应工序",GREEN)
  label(r,"→",GREEN)
  local c=box(r,mid)
  label(c,title(n.kind,n.name,n.temperature),GOLD,mid-26)
  label(c,"供给  "..rate(s,n.supply,n.id),GREEN,mid-26)
  label(c,"需求  "..rate(s,n.demand,n.id),BLUE,mid-26)
  c.add{type="line"}
  for _,role in ipairs{"input","goal","surplus"} do
    local b=n[role]
    if b then
      label(c,roles[role].."  "..port_rate(s,b),GOLD,mid-26)
      if b.target then label(c,"计划产量  "..rate(s,b.amount,b.net),GREEN,mid-26) end
    end
  end
  local delta=n.supply-n.demand
  if not (n.input or n.goal or n.surplus) then
    label(c,math.abs(delta)<1e-8 and "内部平衡" or (delta>0 and "净产出  " or "需外供  ")..rate(s,math.abs(delta),n.id),GOLD,mid-26)
  end
  label(r,"→",BLUE)
  endpoints(r,s,n.sinks,side,"消耗工序",BLUE)
  label(parent,"按物品或流体名称汇总 Planner 端口。同名物料可能有多个来源，实际线路和分配比例尚未确定。",DIM,w-8)
end

function U.close(player)
  Client.cancel_delivery(player.index)
  Client.links[player.index]=nil
  local frame=player.gui.screen.fcc_main
  if frame then frame.destroy() end
end
local Diagnostics=require("scripts.diagnostics")
local function connection(index)
  if game.is_multiplayer() then return "多人只读",DIM,"多人游戏可查看产线，不连接本机编译器。" end
  local link=Client.links[index] or {}
  local c=Client.players[index]
  local hint="Mod  "..Build.build.."\n后端  "..(link.build or "未连接").."\n点击重新检测本机后端。只看产线和导出快照无需连接。"
  if link.status=="mismatch" then
    return "后端构建不匹配",GOLD,"请关闭旧后端，使用与 Mod 同一套构建的程序。\n"..hint
  end
  if link.status=="unsupported" then return "后端协议不匹配",GOLD,hint end
  if c and (c.pending or c.poll_at) then
    if c.stage then return "后端计算中",BLUE,c.stage end
    if c.pending and c.pending.operation=="hello" then return "后端连接中",BLUE,hint end
    return "后端通信中",BLUE,hint
  end
  if link.status=="offline" then
    return "后端未响应",{1,0.55,0.45},"请检查本机程序和 Steam 启动选项，手动启动游戏需启用 --enable-lua-udp。\n"..hint
  end
  if link.status=="online" or link.status=="busy" then
    local suffix=link.cuda and "CUDA 可用" or "CPU"
    return (link.status=="busy" and "后端忙碌  " or "后端在线  ")..suffix,link.status=="busy" and GOLD or GREEN,hint
  end
  return game.tick_paused and "暂停中 · 点击检测后端" or "后端检测中",GOLD,hint
end
function U.status(player)
  local frame=player.gui.screen.fcc_main
  if not frame then return end
  local l=frame.header.backend
  local caption,color,tip=connection(player.index)
  if l.caption~="●  "..caption then
    l.caption="●  "..caption
    l.style.font_color=color
  end
  if l.tooltip~=tip then l.tooltip=tip end
  local r=Diagnostics.last[player.index]
  local export=frame.header.diagnostic
  if export.visible~=(r~=nil) then export.visible=r~=nil end
  if r then
    local d=r.diagnostic
    export.tooltip=d.id.."   "..d.stage.."\n"..d.error.."\n保存到 script-output/factorycc/reports。含 Mod 清单、可用的生产快照与编译设置，不含工厂名称、备注和蓝图。仅写入本机。"
  end
end
function U.draw(player,s)
  local screen=player.gui.screen
  local frame=screen.fcc_main
  local scale=player.display_scale
  local width=math.max(640,math.min(1200,math.floor(player.display_resolution.width/scale)-32))
  local height=math.max(410,math.min(728,math.floor(player.display_resolution.height/scale)-40))
  local fresh=not frame
  if fresh then
    frame=screen.add{type="frame",name="fcc_main",direction="vertical"}
    local head=row(frame)
    head.name="header"
    local revision=Build.build:sub(#Build.release+2)
    local suffix=Build.version==Build.release and "" or " · 内部构建 "..revision
    local t=head.add{type="label",caption="FCC "..Build.release..suffix,style="frame_title"}
    t.style.maximal_width=width-390
    t.tooltip="FactoryCC "..Build.build.."\n"..Build.commit
    t.drag_target=frame
    local d=head.add{type="empty-widget",style="draggable_space_header"}
    d.style.horizontally_stretchable=true
    d.style.height=24
    d.drag_target=frame
    head.add{type="button",name="diagnostic",caption="导出错误报告",tags={fcc="diagnostic"}}
    head.add{type="label",name="backend",tags={fcc="health"}}
    head.add{type="sprite-button",sprite="utility/close",style="frame_action_button",tooltip="关闭  [Esc]",tags={fcc="close"}}
    frame.add{type="flow",direction="vertical",name="body"}
  end
  frame.style.width=width
  frame.style.height=height
  U.status(player)
  local body=frame.body
  body.clear()
  body.style.vertically_stretchable=true
  body.style.vertical_spacing=8
  local g=s.g
  local model=g and s.tab==1 and Graph.layout(g,s.focus,s.part,s.hide)
  local bar=row(body)
  if g then
    local f=label(bar,g.name,GOLD)
    local goals,surplus=0,0
    for _,b in ipairs(g.boundaries) do
      if b.role=="goal" then goals=goals+1 elseif b.role=="surplus" then surplus=surplus+1 end
    end
    local products=goals.." 个目标"..(surplus>0 and "     "..surplus.." 种副产物" or "")
    local detail=width>=1030 and (goals>1 or surplus>0)
    f.style.maximal_width=math.max(60,width-(s.packed and 715 or 600)-(detail and 160 or 0))
    f.style.single_line=true
    f.tooltip={"",g.name,"\n",products}
    local count=#g.lines.." 个机器组     "..g.devices.." 台设备     "..#g.nets.." 种物料"
    if detail then count=count.."     "..products end
    if width>=820 or not s.packed then
      label(bar,"   "..count,DIM).tooltip="按工序向上取整，共 "..number(g.equivalent).." 台等效设备"
    else
      f.tooltip={"",g.name,"\n",count,"\n",products}
    end
  else label(bar,"生产规划",GOLD) end
  fill(bar)
  if s.packed then
    local export=button(bar,"导出快照","export",nil,"将已导入的工厂及设备目录写入 script-output/factorycc，供离线网页导入。")
    export.enabled=not game.is_multiplayer()
    if not export.enabled then export.tooltip="导出编译快照仅支持单人游戏。" end
    local b=button(bar,"编译蓝图","tab",4,"编译已导入的规划。如果已在 FP 中修改，请先同步。")
    b.toggled=s.tab==4
    b.enabled=not game.is_multiplayer()
    if not b.enabled then b.tooltip="本机编译仅支持单人游戏。" end
  end
  button(bar,g and "同步 FP 规划" or "导入 FP 规划","sync",nil,"读取 Factory Planner 当前工厂。修改或切换工厂后，请手动同步。计划变化时保留设备和布局偏好，重置进料规则和旧蓝图。","fcc_import")
  if g then
    local tabs=row(body)
    for i,text in ipairs{"产线图","机器组","物料供需"} do
      local b=button(tabs,text,"tab",i)
      b.toggled=s.tab==i
      b.enabled=i~=3 or #g.nets>0
    end
    fill(tabs)
    if model and #g.boundaries>0 and (not model.focus or width>1010) then
      button(tabs,s.hide and "显示输入输出" or "隐藏输入输出","boundary",nil,"切换全厂外供、目标和副产物节点")
    end
    if model and model.focus then
      button(tabs,"‹","group_prev").enabled=model.focus>1
      label(tabs,"组 "..model.focus.." / "..#g.lines,GOLD)
      button(tabs,"›","group_next").enabled=model.focus<#g.lines
      if model.pages>1 then
        button(tabs,"上页","prev").enabled=model.part>1
        label(tabs,model.part.." / "..model.pages,DIM)
        button(tabs,"下页","next").enabled=model.part<model.pages
      end
    end
    if s.back and not (model and model.focus and width<925) then button(tabs,"返回","back",nil,"返回上一个视图") end
    if s.tab~=4 and not (model and model.focus and width<810) then button(tabs,s.minute and "每分钟" or "每秒","rate",nil,"切换流量单位") end
  end
  if s.tab==4 then
    Bench.draw(body,player,width-86)
    if fresh then frame.force_auto_center() player.opened=frame end
    return
  end
  local panel=body.add{type="frame",direction="vertical",style="fcc_canvas",name="graph"}
  panel.style.padding=12
  panel.style.horizontally_stretchable=true
  panel.style.vertically_stretchable=true
  local moving=model and s.pan
  local policy=moving and "never" or "auto"
  local sc=panel.add{type="scroll-pane",name="canvas",horizontal_scroll_policy=policy,vertical_scroll_policy=policy}
  local w=math.max(500,width-86)
  local h=math.max(120,height-(s.error and 262 or 216)-(moving and 26 or 0))
  local host=sc
  if model then Nav.prepare(s,model,w,h) end
  if moving then
    sc.style.size={w,h}
    sc.tags={fcc="surface"}
    local pad=sc.add{type="frame",style="fcc_canvas",name="pad",direction="vertical",tags={fcc="surface"}}
    pad.style.size={math.max(w,s.viewport.width),math.max(h,s.viewport.height)}
    pad.style.left_margin=-s.x
    pad.style.top_margin=-s.y
    host=pad
  else
    sc.style.horizontally_stretchable=true
    sc.style.vertically_stretchable=true
  end
  local content=col(host)
  if not g then
    content.style.padding=24
    label(content,"从 Factory Planner 导入规划",GOLD).style.font="heading-1"
    label(content,s.error or "请在 Factory Planner 中选定并求解工厂。",nil,w-60)
    label(content,"点击右上角的「导入 FP 规划」。查看产线图无需开启本机后端。",DIM,w-60)
  elseif s.tab==1 then
    local anchor=overview(content,s,w,h,model)
    if anchor then sc.scroll_to_element(anchor,"top-third") end
    if moving then
      -- A drag must begin and end on the same hit target, including over cards.
      local function passthrough(el)
        el.ignored_by_interaction=true
        for _,child in pairs(el.children) do passthrough(child) end
      end
      passthrough(content)
    end
  elseif s.tab==2 then devices(content,s,w)
  else network(content,s,w) end
  if model then
    local v=s.viewport
    local tools=row(body)
    tools.style.horizontal_spacing=5
    if model.focus then button(tools,"全图","all",nil,"返回全部机器组和产线") end
    button(tools,"−","smaller",nil,"缩小").enabled=v.cell>Nav.minimum
    button(tools,number(v.cell*100/16).."%","reset",nil,"恢复 100% 并回到起点").style.width=80
    button(tools,"+","larger",nil,"放大").enabled=v.cell<32
    button(tools,"适应窗口","fit",nil,"选取能放下图形的最大档位").toggled=s.fit or false
    button(tools,s.pan and "结束平移" or "平移","pan",nil,"平移模式下，按住鼠标右键移动后松开，或先后右键点击两个位置。").toggled=s.pan or false
    if s.pan then
      for _,a in ipairs{{"←","west"},{"↑","north"},{"↓","south"},{"→","east"}} do
        button(tools,a[1],a[2],nil,"向该方向查看半屏").style.width=32
      end
      fill(tools)
      label(tools,model.focus and "局部图" or "全厂图",DIM)
      local status=label(body,"右键拖动后松开，或右键点取起点和终点",BLUE)
      status.name="pan_status"
    else
      fill(tools)
      if width>780 then
        label(tools,model.focus and "局部图" or "全厂图",DIM)
        label(tools,"同色追踪供料路径",BLUE).tooltip="相邻连线优先使用不同颜色。双箭头表示回流，空心箭头表示多来源候选。"
        if model.loops>0 then label(tools,"  » 回流",GOLD) end
        for _,edge in ipairs(model.edges) do
          if edge.shared then label(tools,"  ▷ 多来源",DIM) break end
        end
      end
    end
  else
    label(body,"使用已导入的规划，修改后请手动同步",DIM)
  end
  if fresh then frame.force_auto_center() player.opened=frame end
end
return U
