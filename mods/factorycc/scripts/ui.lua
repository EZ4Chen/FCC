local Locale=require("scripts.locale")
return Locale.view(function(tr,lang)
  local Nav=require("scripts.navigation")
  local U={}
  local Bench=require("scripts.workbench")[lang]
  local Client=require("scripts.client")
  local Build=require("scripts.build")
  local W=require("scripts.widgets")[lang]
  local GOLD,BLUE,GREEN,DIM=W.GOLD,W.BLUE,W.GREEN,W.DIM
  local row,col,fill,label,button=W.row,W.col,W.fill,W.label,W.button
  local number,proto,icon,title,box=W.number,W.proto,W.icon,W.title,W.box
  local function rate(s,n,id)
    local net=s.g.nets[id]
    if net and net.kind=="entity" then return W.service_rate(net.name,n) end
    return number(n*(s.minute and 60 or 1))..(s.minute and " /min" or " /s")
  end
  local port_names={ingredient=tr("原料","Ingredient"),fuel=tr("燃料","Fuel"),product=tr("产物","Product"),byproduct=tr("副产物","Byproduct")}
  local function net_hint(s,p)
    local n=s.g.nets[p.net]
    return {"",title(n.kind,n.name,n.temperature),"\n",port_names[p.role],"   ",rate(s,p.amount,p.net),tr("\n供应工序 ","\nSuppliers "),#n.sources,tr("   消耗工序 ","   Consumers "),#n.sinks,tr("\n点击查看物料网络","\nClick to view the material network")}
  end
  local function line_button(parent,l,width)
    local text={"",("#%02d    "):format(l.id),title("recipe",l.recipe)}
    local b=button(parent,text,"line",l.id,{"",title("recipe",l.recipe),"\n",title("entity",l.machine)," × ",l.count,tr("\n查看设备和端口","\nView machines and ports")})
    b.style.width=width
    b.style.horizontal_align="left"
    return b
  end
  local Graph=require("scripts.graph")
  local roles={input=tr("外部输入","External input"),goal=tr("目标输出","Target output"),surplus=tr("副产物","Byproduct"),shared=tr("共享物料","Shared material")}
  local function port_rate(s,b)
    return rate(s,b.target or b.amount,b.net)
  end
  local function difference(s,b)
    if b.target==nil then return b.role=="goal" and tr("计划产量","Planned output") or nil end
    local delta=b.target-b.amount
    if math.abs(delta)<1e-8 then return tr("计划满足","Target met") end
    return (delta>0 and tr("缺 ","Short ") or tr("超 ","Extra "))..rate(s,math.abs(delta),b.net)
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
      or {"",name,"\n",title("entity",l.machine)," × ",l.count,tr("\n点击查看机器组","\nClick to view the machine group")}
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
    if b.target then hint[#hint+1]=tr("\n计划产量    ","\nPlanned output    ")..rate(s,b.amount,b.net) end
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
    local hint={"",title("recipe",l.recipe),"\n",title("entity",l.machine)," × ",l.count,tr("\n点击查看输入、输出和设备配置","\nClick to view inputs, outputs and equipment")}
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
      label(foot,tr("仅消耗原料","Consumes only"),DIM,w-40)
    end
    local local_view=button(foot,"◎","focus",l.id,tr("只看该机器组和直接上下游","Show only this group and its immediate suppliers and consumers"))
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
    local change=(delta<0 and tr("净耗 ","Net use ") or delta>0 and tr("净增 ","Net gain ") or tr("净变动 ","Net change "))..number(math.abs(delta))
    local variable=v.minimum<v.give-1e-8
    local output=(variable and tr("期望产出 ","Expected output ") or tr("产出 ","Output "))..number(v.give)
    return {"",title(n.kind,n.name,n.temperature),tr("   投入 ","   Input ")..number(v.take).."   "..output,
      "\n"..(variable and tr("保证返还 ","Guaranteed return ") or tr("返还 ","Return "))..number(guaranteed).."   "..(variable and tr("期望","Expected") or "")..change}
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
      text[#text+1]=tr("\n工序内回流 · 每批基础配方，未计生产力加成","\nInternal return · per base craft, before productivity")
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
    if e.shared then text[#text+1]=tr("\n多个供应组，箭头仅表示可能的依赖","\nMultiple suppliers. Arrows show possible dependencies only") end
    if e.feedback then text[#text+1]=tr("\n回流到上游工序","\nReturns to an upstream step") end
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
    if #ports==0 then label(panel,tr("无物品或流体","No items or fluids"),DIM) end
    for _,p in ipairs(ports) do
      local n=s.g.nets[p.net]
      local b=button(panel,title(n.kind,n.name,n.temperature),"net",n.id,net_hint(s,p))
      b.style.width=w-26
      b.style.horizontal_align="left"
      label(panel,port_names[p.role].."   "..rate(s,p.amount,p.net),color)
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
    label(top,{"",tr("机器组 #","Machine group #"),l.id,"    ",title("recipe",l.recipe)},GOLD,w-206)
    fill(top)
    button(top,tr("上下游","Neighbors"),"focus",l.id,tr("只看该机器组和直接上下游","Show only this group and its immediate suppliers and consumers"))
    button(top,"‹","prev_line",nil,tr("上一道工序","Previous step")).enabled=l.id>1
    button(top,"›","next_line",nil,tr("下一道工序","Next step")).enabled=l.id<#s.g.lines
    local r=row(parent)
    r.style.vertical_align="top"
    local side=math.floor((w-82)*0.285)
    local mid=w-82-2*side
    port_list(r,s,l.inputs,side,tr("输入  ·  工序合计","Inputs  ·  Step total"),BLUE)
    label(r,"→",BLUE)
    local c=box(r,mid)
    local cw=mid-28
    label(c,{"",title("entity",l.machine),"  × ",l.count},GOLD,cw)
    label(c,{"",tr("等效 ","Equivalent ")..W.count(l.amount," 台","machine").."    ",proto("quality",l.quality) and title("quality",l.quality) or l.quality},DIM,cw)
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
    label(c,tr("设备 #","Machine #")..s.unit,GOLD,cw)
    if #l.modules>0 then modules(c,l.modules,cw) else label(c,tr("未配置插件","No modules"),DIM) end
    if l.fuel and l.fuel.name then label(c,tr("燃料  ","Fuel  ")..l.fuel.name,nil,cw) end
    if l.beacon then
      label(c,{"",title("entity",l.beacon.name),"   ",l.beacon.quality},nil,cw)
      label(c,tr("FP 基准 ","FP baseline ")..number(l.beacon.amount)..tr(" 座/台，实际覆盖见编译报告"," per machine. See results for actual coverage"),DIM,cw)
      if l.beacon.per then label(c,tr("FP 估算用电按每台 ","FP power estimate allocates ")..number(l.beacon.per)..tr(" 座分摊"," beacons per machine"),DIM,cw) end
      modules(c,l.beacon.modules,cw)
    end
    if l.returns and #l.returns>0 then
      label(c,tr("工序内回流 · 每批基础配方","Internal return · per base craft"),GOLD,cw)
      for _,v in ipairs(l.returns) do label(c,batch_flow(s.g,v),nil,cw) end
      label(c,tr("未计生产力加成。一次投料见编译结果。","Before productivity. See the result for the initial charge."),DIM,cw)
    end
    label(r,"→",GREEN)
    port_list(r,s,l.outputs,side,tr("输出  ·  工序合计","Outputs  ·  Step total"),GREEN)
    label(parent,tr("每个图标代表一台规划设备。编号用于查看配置，Planner 未分配单机流量。","Each icon is a planned machine. Select its number to inspect settings. Planner does not assign per-machine flow rates."),DIM,w-8)
  end
  local function endpoints(parent,s,list,w,heading,color)
    local c=box(parent,w)
    label(c,heading,color)
    if #list==0 then label(c,tr("无对应工序","No matching step"),DIM) end
    for _,p in ipairs(list) do
      line_button(c,s.g.lines[p.line],w-26)
      label(c,port_names[p.role].."   "..rate(s,p.amount,p.net),color)
    end
  end
  local function network(parent,s,w)
    local n=s.g.nets[s.net]
    local top=row(parent)
    label(top,{"",tr("物料网络    ","Material network    "),title(n.kind,n.name,n.temperature)},GOLD,w-210)
    fill(top)
    button(top,"‹","prev_net",nil,tr("上一种物料","Previous material")).enabled=n.id>1
    label(top,n.id.." / "..#s.g.nets,DIM)
    button(top,"›","next_net",nil,tr("下一种物料","Next material")).enabled=n.id<#s.g.nets
    local r=row(parent)
    r.style.vertical_align="top"
    local side=math.floor((w-82)*0.34)
    local mid=w-82-2*side
    endpoints(r,s,n.sources,side,tr("供应工序","Suppliers"),GREEN)
    label(r,"→",GREEN)
    local c=box(r,mid)
    label(c,title(n.kind,n.name,n.temperature),GOLD,mid-26)
    label(c,tr("供给  ","Supply  ")..rate(s,n.supply,n.id),GREEN,mid-26)
    label(c,tr("需求  ","Demand  ")..rate(s,n.demand,n.id),BLUE,mid-26)
    c.add{type="line"}
    for _,role in ipairs{"input","goal","surplus"} do
      local b=n[role]
      if b then
        label(c,roles[role].."  "..port_rate(s,b),GOLD,mid-26)
        if b.target then label(c,tr("计划产量  ","Planned output  ")..rate(s,b.amount,b.net),GREEN,mid-26) end
      end
    end
    local delta=n.supply-n.demand
    if not (n.input or n.goal or n.surplus) then
      label(c,math.abs(delta)<1e-8 and tr("内部平衡","Balanced") or (delta>0 and tr("净产出  ","Net output  ") or tr("需外供  ","External supply  "))..rate(s,math.abs(delta),n.id),GOLD,mid-26)
    end
    label(r,"→",BLUE)
    endpoints(r,s,n.sinks,side,tr("消耗工序","Consumers"),BLUE)
    label(parent,tr("按物品或流体名称汇总 Planner 端口。同名物料可能有多个来源，实际线路和分配比例尚未确定。","Planner ports are grouped by item or fluid name. A material can have several sources. Routes and split ratios are still undecided."),DIM,w-8)
  end

  function U.close(player)
    local frame=player.gui.screen.fcc_main
    if frame then frame.destroy() end
  end
  local Diagnostics=require("scripts.diagnostics")
  local function connection(index)
    if game.is_multiplayer() then return tr("多人只读","Read-only"),DIM,tr("多人游戏可查看产线，不连接本机编译器。","Multiplayer supports the production graph only. The local compiler stays disconnected.") end
    local c=Client.players[index] or {}
    local hint="Mod  "..Build.version..tr("\n后端  ","\nBackend  ")..(c.backend or tr("未连接","Disconnected"))
    hint=hint.."\nMod API "..Build.api.."  ·  "..tr("后端 API ","Backend API ")..tostring(c.backend_api or "—")
    if c.backend_build then hint=hint.."\n"..Build.build.."\n"..c.backend_build end
    if c.platform and c.architecture then
      hint=hint.."\n"..c.platform.." · "..c.architecture
    end
    if c.status=="mismatch" then
      return tr("接口不兼容","Incompatible API"),GOLD,(c.error or "").."\n"..hint
    end
    if c.status=="unsupported" then return tr("后端协议不匹配","Protocol mismatch"),GOLD,hint end
    if c and (c.pending or c.poll_at) then
      if c.stage then return tr("后端计算中","Compiling"),BLUE,c.stage end
      if c.pending and c.pending.operation=="hello" then return tr("后端连接中","Connecting"),BLUE,hint end
      return tr("后端通信中","Transferring"),BLUE,hint
    end
    if c.status=="offline" then
      return tr("后端未响应","No response"),{1,0.55,0.45},tr("请单独启动 FactoryCC，并核对终端与模组设置中的后端端口。\n","Start FactoryCC separately. Check the backend port in the terminal and Mod settings.\n")..hint
    end
    if c.status=="online" or c.status=="busy" then
      local suffix=c.cuda and tr("CUDA 可用","CUDA available") or "CPU"
      return (c.status=="busy" and tr("后端忙碌  ","Busy  ") or tr("已连接  ","Connected  "))..suffix,c.status=="busy" and GOLD or GREEN,hint
    end
    return tr("离线","Offline"),DIM,hint..tr("\n浏览产线图无需连接。","\nThe production graph works offline.")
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
    local c=Client.players[player.index]
    local action=frame.header.session
    local attached=c and (c.session or c.pending)
    local s=storage.views and storage.views[player.index]
    action.visible=not game.is_multiplayer() and (attached~=nil or (s~=nil and s.packed~=nil and s.tab~=4))
    action.caption=attached and tr("断开","Disconnect") or tr("连接后端","Connect")
    action.tags={fcc=attached and "cc_disconnect" or "cc_connect"}
    action.tooltip=attached and tr("停止本次任务并释放编译缓存，保留导入的 FP 规划和偏好。","Stop this task and release the compilation cache. The imported FP plan and preferences are kept.") or
      tr("先启动本机 FactoryCC 后端。连接成功后采集并提交已导入的规划。","Start the local FactoryCC backend first. A successful connection measures and sends your imported plan.")
    local r=Diagnostics.last[player.index]
    local export=frame.header.diagnostic
    if export.visible~=(r~=nil) then export.visible=r~=nil end
    if r then
      local d=r.diagnostic
      export.tooltip=d.id.."   "..(d.title or d.stage).."\n"..d.error..tr("\n保存到 script-output/factorycc/reports。含 Mod 清单、可用的生产快照与编译设置，不含工厂名称、备注和蓝图。仅写入本机。","\nSave locally to script-output/factorycc/reports. Includes the mod list, available production snapshot and settings. Excludes factory names, notes and blueprints.")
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
      local t=head.add{type="label",caption="FCC "..Build.version,style="frame_title"}
      t.style.maximal_width=width-tr(390,450)
      t.tooltip="FactoryCC "..Build.build.."\n"..Build.commit
      t.drag_target=frame
      local d=head.add{type="empty-widget",style="draggable_space_header"}
      d.style.horizontally_stretchable=true
      d.style.height=24
      d.drag_target=frame
      head.add{type="button",name="diagnostic",caption={"fcc.diagnostic"},tags={fcc="diagnostic"}}
      head.add{type="label",name="backend"}
      head.add{type="button",name="session"}
      head.add{type="sprite-button",sprite="utility/close",style="frame_action_button",tooltip={"fcc.close"},tags={fcc="close"}}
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
      local products=W.count(goals," 个目标","target")..(surplus>0 and "     "..W.count(surplus," 种副产物","byproduct") or "")
      local detail=width>=tr(1030,1150) and (goals>1 or surplus>0)
      f.style.maximal_width=math.max(60,width-(s.packed and tr(715,850) or tr(600,695))-(detail and tr(160,205) or 0))
      f.style.single_line=true
      f.tooltip={"",g.name,"\n",products}
      local count=W.count(#g.lines," 个机器组","group").."     "..W.count(g.devices," 台设备","machine").."     "..W.count(#g.nets," 种物料","material")
      if detail then count=count.."     "..products end
      if width>=tr(820,950) or not s.packed then
        label(bar,"   "..count,DIM).tooltip=tr("按工序向上取整，共 ","Rounded up per step, total ")..W.count(g.equivalent," 台等效设备","equivalent machine")
      else
        f.tooltip={"",g.name,"\n",count,"\n",products}
      end
    else label(bar,tr("生产规划","Production plan"),GOLD) end
    fill(bar)
    if s.packed then
      local export=button(bar,tr("导出快照","Export snapshot"),"export",nil,tr(
        "将已导入的工厂及设备目录写入 script-output/factorycc，供离线网页导入。\nShift + 点击可另存 FactoryBench 验收快照，含地图种子、科技和模组设置。请勿公开分享。",
        "Save the imported factory and equipment catalog to script-output/factorycc for the offline web app.\nShift-click to export a private FactoryBench snapshot with the map seed, research and mod settings. Keep it local."))
      export.enabled=not game.is_multiplayer()
      if not export.enabled then export.tooltip=tr("导出编译快照仅支持单人游戏。","Compilation snapshots can only be exported in single-player.") end
      local b=button(bar,tr("编译蓝图","Compile"),"tab",4,tr("编译已导入的规划。如果已在 FP 中修改，请先同步。","Compile the imported plan. Sync changes from FP first."))
      b.toggled=s.tab==4
      b.enabled=not game.is_multiplayer()
      if not b.enabled then b.tooltip=tr("本机编译仅支持单人游戏。","Local compilation requires single-player.") end
    end
    button(bar,g and tr("同步 FP 规划","Sync FP plan") or tr("导入 FP 规划","Import FP plan"),"sync",nil,tr("读取 Factory Planner 当前工厂。已连接时自动提交变更，离线时仅更新产线图。计划变化时保留设备和布局偏好，重置进料规则和旧蓝图。","Read the current Factory Planner factory. Sync sends changes over the existing connection or updates only the graph when offline. Changed plans keep equipment and layout preferences but clear inlet rules and old blueprints."),"fcc_import")
    if g then
      local tabs=row(body)
      for i,text in ipairs{tr("产线图","Graph"),tr("机器组","Machines"),tr("物料供需","Materials")} do
        local b=button(tabs,text,"tab",i)
        b.toggled=s.tab==i
        b.enabled=i~=3 or #g.nets>0
      end
      fill(tabs)
      if model and #g.boundaries>0 and (not model.focus or width>1010) then
        button(tabs,s.hide and tr("显示输入输出","Show I/O") or tr("隐藏输入输出","Hide I/O"),"boundary",nil,tr("切换全厂外供、目标和副产物节点","Toggle external inputs, targets and byproducts"))
      end
      if model and model.focus then
        button(tabs,"‹","group_prev").enabled=model.focus>1
        label(tabs,tr("组 ","Group ")..model.focus.." / "..#g.lines,GOLD)
        button(tabs,"›","group_next").enabled=model.focus<#g.lines
        if model.pages>1 then
          button(tabs,tr("上页","Prev"),"prev").enabled=model.part>1
          label(tabs,model.part.." / "..model.pages,DIM)
          button(tabs,tr("下页","Next"),"next").enabled=model.part<model.pages
        end
      end
      if s.back and not (model and model.focus and width<925) then button(tabs,tr("返回","Back"),"back",nil,tr("返回上一个视图","Return to the previous view")) end
      if s.tab~=4 and not (model and model.focus and width<810) then button(tabs,s.minute and tr("每分钟","Per min") or tr("每秒","Per sec"),"rate",nil,tr("切换流量单位","Switch flow units")) end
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
      label(content,tr("从 Factory Planner 导入规划","Import a plan from Factory Planner"),GOLD).style.font="heading-1"
      label(content,s.error or tr("请在 Factory Planner 中选定并求解工厂。","Select a factory and solve it in Factory Planner."),nil,w-60)
      label(content,tr("点击右上角的「导入 FP 规划」。查看产线图无需开启本机后端。","Click Import FP plan at the top right. The graph works without the local backend."),DIM,w-60)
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
      if model.focus then button(tools,tr("全图","All"),"all",nil,tr("返回全部机器组和产线","Return to all groups and lines")) end
      button(tools,"−","smaller",nil,tr("缩小","Zoom out")).enabled=v.cell>Nav.minimum
      button(tools,number(v.cell*100/16).."%","reset",nil,tr("恢复 100% 并回到起点","Reset to 100% and return to the origin")).style.width=80
      button(tools,"+","larger",nil,tr("放大","Zoom in")).enabled=v.cell<32
      button(tools,tr("适应窗口","Fit"),"fit",nil,tr("选取能放下图形的最大档位","Use the largest zoom that fits the graph")).toggled=s.fit or false
      button(tools,s.pan and tr("结束平移","End pan") or tr("平移","Pan"),"pan",nil,tr("平移模式下，按住鼠标右键移动后松开，或先后右键点击两个位置。","In pan mode, drag with the right mouse button or right-click two points in sequence.")).toggled=s.pan or false
      if s.pan then
        for _,a in ipairs{{"←","west"},{"↑","north"},{"↓","south"},{"→","east"}} do
          button(tools,a[1],a[2],nil,tr("向该方向查看半屏","Move half a screen in this direction")).style.width=32
        end
        fill(tools)
        label(tools,model.focus and tr("局部图","Detail") or tr("全厂图","Factory"),DIM)
        local status=label(body,{"fcc.pan"},BLUE)
        status.name="pan_status"
      else
        fill(tools)
        if width>780 then
          label(tools,model.focus and tr("局部图","Detail") or tr("全厂图","Factory"),DIM)
          label(tools,tr("同色追踪供料路径","Trace by color"),BLUE).tooltip=tr("相邻连线优先使用不同颜色。双箭头表示回流，空心箭头表示多来源候选。","Adjacent paths use different colors where possible. Double arrows indicate returns and hollow arrows indicate multiple possible sources.")
          if model.loops>0 then label(tools,tr("  » 回流","  » Return"),GOLD) end
          for _,edge in ipairs(model.edges) do
            if edge.shared then label(tools,tr("  ▷ 多来源","  ▷ Sources"),DIM) break end
          end
        end
      end
    else
      label(body,tr("使用已导入的规划，修改后请手动同步","Using imported plan. Sync manually after edits"),DIM)
    end
    if fresh then frame.force_auto_center() player.opened=frame end
  end
  return U
end)
