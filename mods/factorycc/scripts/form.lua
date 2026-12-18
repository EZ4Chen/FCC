-- The backend supplies both the installed catalogue and initial choices.
-- Only explicit hardware and layout preferences follow the player across
-- plans. Flow, feed rules and production choices belong to a single snapshot.
local W=require("scripts.widgets")
local row,label,title,number=W.row,W.label,W.title,W.number
local F={area_note="计算主体面积时，先排除每个物品入口专用的两个地下带端点和常量运算器，再取其余全部实体的外接矩形。电杆和其他功能设施都计入。"}
local groups={
  {"belts","传送带与配套地下带",true},{"arms","机械臂",true},{"poles","供电设施",true},
  {"chests","成品箱"},{"pipes","管道"},{"buried_pipes","地下管道"},{"tanks","读数储罐"}
}
local shapes={{"auto","自动紧凑"},{"tall","瘦高    1 ∶ 2"},{"portrait","偏高    2 ∶ 3"},
  {"square","正方    1 ∶ 1"},{"landscape","偏宽    3 ∶ 2"},{"wide","矮胖    2 ∶ 1"}}
local edges={{"","自动安排"},{"left","从左侧进料"},{"right","从右侧进料"},{"top","从上侧进料"},{"bottom","从下侧进料"},
  {"left+","左进右出 · 贯通"},{"right+","右进左出 · 贯通"},{"top+","上进下出 · 贯通"},{"bottom+","下进上出 · 贯通"}}
local budgets={{"workers","CPU 线程"},{"islands","独立起点"},{"rounds","迭代轮数"},{"samples","每轮样本"},
  {"passes","内循环上限"},{"seed","随机种子"},{"max_area","主体面积上限（格，可留空）"}}

local function keys(t)
  local list={}
  for k in pairs(t) do list[#list+1]=k end
  table.sort(list)
  return list
end
local function set(values)
  local chosen={}
  for _,v in ipairs(values) do chosen[v]=true end
  return chosen
end
local function used(c,k)
  if k=="tanks" then
    for _,v in pairs(c.form.outlet_rules or {}) do if v.kind=="fluid" then return true end end
    for _,charge in ipairs(c.form.startup or {}) do if charge.kind=="fluid" then return true end end
    return c.inventory or c.form.liquid_guards~=nil
  end
  if k=="chests" then return c.form.settings.delivery=="chest" end
  if k=="pipes" or k=="buried_pipes" then return c.form.fluids end
  return true
end

local function preferences(index)
  storage.fcc_preferences=storage.fcc_preferences or {}
  local p=storage.fcc_preferences[index]
  if not p then
    p={devices={}}
    storage.fcc_preferences[index]=p
  end
  return p
end
local function init(c)
  local d=c.form
  local f=d.settings
  local p=preferences(c.index)
  if p.shape then f.optimization.shape=p.shape end
  if p.limit then f.limit=p.limit f.optimization.auto_limit=false end
  if f.adjustable~=nil and p.adjustable~=nil then f.adjustable=p.adjustable end
  c.devices={}
  for _,group in ipairs(groups) do
    local k=group[1]
    local saved=p.devices[k]
    if saved then
      local available={}
      for _,v in ipairs(d.options[k]) do
        if saved[v.name] then available[v.name]=true end
      end
      c.devices[k]=available
    else
      c.devices[k]=set(f.allowed_devices[k] or d.defaults[k] or {})
    end
  end
  c.rules=f.input_rules or {}
  c.limits={}
  c.freshness={}
  c.reliability=f.reliability and tostring(f.reliability*100)
  c.horizon=f.risk_horizon and tostring(f.risk_horizon)
  for k,q in pairs(f.freshness or {}) do c.freshness[k]=tostring(q*100) end
  for k,q in pairs(f.input_limits or {}) do c.limits[k]=tostring(q) end
  c.inventory=f.reserves~=nil
  c.stock={}
  for fluid in pairs(d.consumers) do c.stock[fluid]={chosen={}} end
  for _,r in ipairs(f.reserves or {}) do c.stock[r.fluid]={minimum=r.minimum,chosen=set(r.consumers)} end
end

local function field(parent,caption)
  local r=row(parent)
  local t=label(r,caption,W.BLUE,208)
  t.tooltip=caption
  return r
end
local function select_one(parent,caption,items,value,tags,n)
  local r=caption and field(parent,caption) or parent
  local labels,values,index={},{},0
  for i=1,n or #items do
    labels[i],values[i]=items[i][2],items[i][1]
    if values[i]==value then index=i end
  end
  tags.values=values
  local e=r.add{type="drop-down",items=labels,selected_index=index,tags=tags}
  e.style.width=caption and 282 or 156
  return e
end
local function integer(parent,caption,value,tags)
  local r=field(parent,caption)
  local e=r.add{type="textfield",numeric=true,allow_decimal=false,allow_negative=false,
    text=value and tostring(value) or "",tags=tags}
  e.style.width=130
  return e
end

local function layout(parent,c,w)
  local f=c.form.settings
  local o=f.optimization
  local g=c.form.graph
  label(parent,("计划  %d / %d 台机器    %d 道工序    %d 种物料    %d 条依赖    %d 个机器端口")
    :format(g.machines,g.machine_limit,g.steps,g.nets,g.edges,g.machine_ports),W.BLUE,w).tooltip=
    "每对有供需关系的工序按方向计一次。端口按各工序的计划台数展开，含燃料。机器本身占地 "..g.machine_area.." 格，未计物流和供电。"
  select_one(parent,"厂区外形",shapes,o.shape or "auto",{cc="optimization",key="shape"})
  select_one(parent,"生产设备",{{"fixed","固定机器、插件和配方"},{"resize","按交付量重算台数"}},
    f.fixed_machines and "fixed" or "resize",{cc="machines"}).enabled=not (c.inventory or c.form.startup)
  if f.optimize_beacons~=nil then
    parent.add{type="checkbox",caption="自动优化插件塔覆盖",state=f.optimize_beacons,tags={cc="optimize_beacons"}}
    label(parent,"按实测速度分配每台机器的负载。允许重算设备时同时优化机数。关闭后每台保持规划覆盖数，仍可共用塔。",W.DIM,w)
  end
  for k,q in pairs(c.form.objectives or {}) do
    label(parent,{"",title("entity",k),"   ",W.service_rate(k,q),"    由设备直接交付"},W.BLUE,w)
  end
  local products=next(c.form.targets)~=nil
  if products then
    select_one(parent,"实物交付",{{"belt","传送带或管道"},{"chest","成品箱"}},f.delivery,{cc="setting",key="delivery"})
  end
  if next(c.form.surplus or {}) then
    select_one(parent,"副产物出口",{{"","随成品交付"},{"top-right","右上角集中外排"},{"bottom-right","右下角集中外排"}},
      f.surplus_output or "",{cc="setting",key="surplus_output"})
    label(parent,"集中外排只送出厂内用剩的量。请在厂外持续接收，避免堵塞。",W.DIM,w)
  end
  if next(c.form.outlet_rules or {}) then
    label(parent,"厂内优先 · 外排保留量",W.GOLD,w)
    label(parent,"留空自动计算。能稳定净增的回路从完工增量中分出少量成品，剩余用于扩产。手填时仍保留指定库存。",W.DIM,w)
    for _,key in ipairs(keys(c.form.outlet_rules)) do
      local v=c.form.outlet_rules[key]
      local e=integer(parent,title(v.kind,key),f.outlet_reserves and f.outlet_reserves[key],{cc="outlet_minimum",key=key})
      label(e.parent,"自动 "..number(v.automatic),W.DIM)
    end
  end
  select_one(parent,"信号网络",{{"none","无信号"},{"minimal","最少信号"},{"auto","自动"},{"strong","强控制"}},f.signals,
    {cc="setting",key="signals"})
  label(parent,"无信号要求纯物理分配。最少信号优先减少红绿线。自动平衡抢料，强控制还会检查上游分支。原料充足时放开抓取。",W.DIM,w)
  select_one(parent,"末端限产",{{"off","关闭"},{"quota","按完工脉冲限产"}},f.regulation,
    {cc="setting",key="regulation"}).enabled=products and f.delivery~="chest"
  label(parent,"编译器在满足生产计划的方案中，综合比较主体面积与建造采集工时。",W.DIM,w)
  select_one(parent,"搜索参数",{{"auto","自动"},{"manual","手动 · 搜索页"}},o.mode,{cc="optimization",key="mode"})
  if o.mode=="auto" then
    select_one(parent,"编译强度",{{"quick","快速 · 32 次"},{"standard","标准 · 128 次"},{"fine","精细 · 256 次"}},o.intensity,{cc="optimization",key="intensity"})
  end
  parent.add{type="checkbox",caption="自动选择 CPU 线程数",state=o.auto_workers,tags={cc="automatic",key="auto_workers"}}
  if not o.auto_workers then integer(parent,"CPU 线程",o.workers,{cc="budget",key="workers"}) end
  parent.add{type="checkbox",caption="自动选择每组机器上限",state=o.auto_limit,tags={cc="automatic",key="auto_limit"}}
  if not o.auto_limit then integer(parent,"每组机器上限",f.limit,{cc="limit"}) end
  label(parent,c.form.startup and "启动投料按计划中的固定机数配置。"
    or c.inventory and "库存分流启用时保留计划中的设备和加工量。"
    or f.fixed_machines and "保留本次导入的机器、插件、燃料及计划加工量。"
    or "按交付量重算台数，遵守已填写的原料上限。",W.DIM,w)
end
local function edge_hint(rules)
  local axis
  for _,r in pairs(rules) do
    if r.through then
      local side=(r.edge=="left" or r.edge=="right") and "左右" or "上下"
      if axis and axis~=side then return "贯通带需要沿同一方向拼接，请统一选择左右或上下。" end
      axis=side
    end
  end
  if not axis then return "物品带可从对面接续下一座。贯通时按整条带的运量计算理论拼接座数。" end
  for _,r in pairs(rules) do
    if not r.through and ((r.edge=="left" or r.edge=="right")==(axis=="左右")) then
      return "普通入口会被拼接面遮挡，请改为自动安排，或选择另外两侧。"
    end
  end
  return axis.."拼接，其他入口应避开拼接面。具体位置和理论座数在编译后显示。"
end
function F.startup_reason(parent,sources,w)
  local seen={}
  for _,v in ipairs(sources or {}) do
    if not seen[v.stock] then
      seen[v.stock]=true
      label(parent,{"",title(v.fluid and "fluid" or "item",v.stock),v.stop_at and " 库存达到 "..v.stop_at or " 库存达到上限",
        " 时会暂停联产，首批原料可能攒不齐。请按标记投料一次。"},W.DIM,w)
    end
  end
end
local function inputs(parent,c,w)
  local f=c.form.settings
  if f.reliability then
    local holder=field(parent,"冷启动成功概率（%）")
    holder.add{type="textfield",numeric=true,allow_decimal=true,allow_negative=false,
      text=c.reliability,tags={cc="reliability"}}.style.width=130
  end
  if f.risk_horizon then
    integer(parent,"持续生产库存评估时长（秒）",c.horizon,{cc="horizon"})
  end
  for _,stock in ipairs(keys(c.form.accumulation or {})) do
    local v=c.form.accumulation[stock]
    label(parent,{"","自动积累 ",title("item",v.material)," × ",v.batch,"。初始设置 ",v.target*100,
      "% 时为 ",title("item",stock)," 预留至少 ",v.required," 件空间。更改概率后按新值编译。"},W.BLUE,w)
  end
  if c.form.startup then
    local boxes=false
    label(parent,"一次性启动投料",W.GOLD)
    for _,v in ipairs(c.form.startup) do
      if v.kind=="item" then
        boxes=true
        F.startup_reason(parent,v.blocked_sources,w)
        if v.shared then
          label(parent,{"",title("item",v.material),"    ",v.machines," 台机器共用回收带，每段带头放 ",v.count," 件。箱数和位置见编译报告。"},W.BLUE,w)
        else
          label(parent,{"",title("item",v.material),"    ",v.machines," 个箱，每箱 ",v.count," 件，合计 ",v.count*v.machines," 件。"},W.BLUE,w)
        end
      else
        F.startup_reason(parent,v.blocked_sources,w)
        label(parent,{"",title("fluid",v.material),"    独立入口，",number(v.temperature)," °C。回路在制量 ",number(v.working),"，另留 ",number(v.margin),"。请持续供液到自动停泵。标记是罐内读数，实际投料还包括管网与机器存量。"},W.BLUE,w)
      end
    end
    for _,g in ipairs(c.form.liquid_guards or {}) do
      label(parent,{"",title("fluid",g.fluid),"    回流优先，罐存高于 ",number(g.minimum)," 后才开启回路外的 ",#g.consumers," 道工序。"},W.DIM,w)
    end
    if boxes then
      select_one(parent,"启动箱",{{"manual","木箱 · 手动放入"},{"request","申请箱 · 独立物流网"}},f.startup_mode,{cc="setting",key="startup_mode"})
    end
  end
  select_one(parent,"原料入口",{{"distributed","分散输入 · 就近供货"},{"centralized","集中输入 · 同料并排"}},
    f.input_layout,{cc="setting",key="input_layout"})
  select_one(parent,"单条入口带速上限",{{0,"按允许带组选择"},{1,"15 / 秒"},{2,"30 / 秒"},{3,"45 / 秒"},{4,"60 / 秒"}},
    f.input_tier,{cc="setting",key="input_tier"})
  label(parent,f.input_layout=="centralized" and "同料入口并排，同种物品按入口均分需求。同侧不同原料组之间至少留两格。"
    or "允许同种原料由多个入口供给不同机列。",W.DIM,w)
  label(parent,"规划用量仅供参考。右栏填写每秒上限，留空不限。同料共用上限，贯通带只计本厂取用量。",W.DIM,w)
  for _,k in ipairs(keys(c.form.supplies)) do
    local n=c.form.supplies[k]
    local rule=c.rules[k]
    local value=rule and rule.edge..(rule.through and "+" or "") or ""
    local r=field(parent,{"",title(n.kind,k),"  ",number(n.supply)," /s"})
    select_one(r,nil,edges,value,{cc="edge",key=k},n.kind=="item" and #edges or 5)
    local limit=r.add{type="textfield",numeric=true,allow_decimal=true,allow_negative=false,
      text=c.limits[k] or "",tags={cc="input_limit",key=k},tooltip={"",title(n.kind,k)," 每秒进料上限，留空不限"}}
    limit.style.width=110
    if n.spoil then
      local holder=field(parent,{"",title("item",k)," 入口新鲜度（%）"})
      local fresh=holder.add{type="textfield",numeric=true,allow_decimal=true,allow_negative=false,
        text=c.freshness[k] or "",tags={cc="freshness",key=k},tooltip="选填 0 到 100 之间的正数。留空时报告比较不同新鲜度。"}
      fresh.style.width=110
    end
  end
  label(parent,edge_hint(c.rules),W.DIM,w).name="edge_hint"
end
local function description(v,adjustable)
  if v.kind=="belt" then return number(v.speed).."/s  ·  地下跨度 "..v.span..(v.splitter and "  ·  可分流" or "") end
  if v.kind=="pole" then return v.size[1].." × "..v.size[2].."  ·  供电半径 "..v.radius.."  ·  线长 "..v.wire end
  if v.kind=="arm" then
    local reach=adjustable and v.adjustment and "可达 "..v.adjustment or "固定 "..v.reach.." 格"
    return reach.."  ·  抓取 "..v.hand.."  ·  "..number(v.rotation*21600).."°/秒  ·  "..number(v.watts/1000).." kW"..(v.full and "  ·  满手再转运" or "")
  end
  if v.kind=="pipe-to-ground" then return "地下跨度 "..v.span end
  if v.kind=="tank" then return "容量 "..number(v.volume).."  ·  信号线长 "..v.wire end
  if v.kind=="chest" then return v.size[1].." × "..v.size[2].."  ·  "..v.slots.." 槽" end
  return "四向连接"
end
local function device_text(box,v,adjustable)
  local tip=v.name..(v.tunnel and "   "..v.tunnel or "")..(v.splitter and "   "..v.splitter or "")
  if v.kind=="arm" then
    tip=tip.."\n默认臂长 "..v.reach.." 格，伸缩 "..number(v.extension*60).." 格/秒。"
    if adjustable and v.adjustment then
      tip=tip.."\nBob "..v.adjustment..(v.vectors.offset and " · 可调落点" or " · 默认落点").."。格数按最外圈计算。"
    end
    tip=tip.."\n旋转与伸缩同时进行。实际搬运量还受供料、带速和抓取量影响。"
  end
  box.caption={"",title("entity",v.name),"    ",description(v,adjustable)}
  box.tooltip=tip
end
local function devices(parent,c,w)
  for _,group in ipairs(groups) do
    local k,caption,multi=group[1],group[2],group[3]
    if used(c,k) then
      local opts=c.form.options[k]
      if #opts==0 then
        label(parent,"无可用"..caption,W.GOLD,w)
      elseif multi then
        local heading=row(parent)
        label(heading,caption,W.GOLD)
        if k=="arms" and c.form.settings.adjustable~=nil then
          heading.add{type="checkbox",state=c.form.settings.adjustable,tags={cc="adjustable"},
            caption="启用 Bob 可调取放",tooltip="按队伍科技和各机型权限选择取放格，布局时一起考虑旋转角度、伸缩行程和落点。"}
        end
        for _,v in ipairs(opts) do
          local e=parent.add{type="checkbox",state=c.devices[k][v.name] or false,tags={cc="device",key=k,name=v.name}}
          device_text(e,v,c.form.settings.adjustable)
          e.style.maximal_width=w
        end
      else
        local items,selected={}
        for _,v in ipairs(opts) do
          if c.devices[k][v.name] then selected=v.name end
          items[#items+1]={v.name,{"",title("entity",v.name),"  ",description(v)}}
        end
        select_one(parent,caption,items,selected,{cc="single",key=k})
      end
    end
  end
  if next(c.form.rejected) then
    label(parent,"未参与搜索的设备",W.GOLD)
    for _,k in ipairs(keys(c.form.rejected)) do label(parent,k.."    "..c.form.rejected[k],W.DIM,w) end
  end
end
local function stock(parent,c,w)
  parent.add{type="checkbox",caption="按储罐库存分流",state=c.inventory,tags={cc="inventory"}}
  label(parent,"勾选可以消耗余量的工序，填写储罐读数下限。只有读数高于下限时这些工序才工作。",W.DIM,w)
  if not c.inventory then return end
  local assigned={}
  for _,r in pairs(c.stock) do
    for id in pairs(r.chosen) do assigned[id]=true end
  end
  for _,fluid in ipairs(keys(c.stock)) do
    local r=c.stock[fluid]
    integer(parent,{"",title("fluid",fluid),"  保留线"},r.minimum,{cc="minimum",key=fluid}).enabled=next(r.chosen)~=nil
    for _,v in ipairs(c.form.consumers[fluid]) do
      local chosen=r.chosen[v.id] or false
      local e=parent.add{type="checkbox",caption={"",v.ordinal,"  ",title("recipe",v.recipe)," × ",v.count},
        state=chosen,tags={cc="consumer",key=fluid,name=v.id},tooltip=v.id}
      e.enabled=chosen or not assigned[v.id]
    end
  end
end
local function search(parent,c,w)
  local o=c.form.settings.optimization
  local names={off="关闭 · 直接详布",cpu="CPU 距离场",cuda="CUDA 批量距离场"}
  local choices={}
  for _,k in ipairs(c.guides) do choices[#choices+1]={k,names[k]} end
  select_one(parent,"粗布线",choices,o.guide,{cc="optimization",key="guide"})
  parent.add{type="checkbox",caption="根据布线、供电和库存评估调整布局",state=o.feedback,tags={cc="feedback"}}
  if o.mode=="auto" then
    local g=c.form.graph
    label(parent,("首轮参与评选。%d 道工序可分组，%d 种回流物料，每道工序最多 %d 种输入。实际参数见结果。")
      :format(g.freedom.groupable_rows,g.constraints.return_materials,g.constraints.max_inputs),W.DIM,w)
  end
  for _,v in ipairs(budgets) do
    if v[1]~="workers" and (o.mode=="manual" or v[1]=="seed" or v[1]=="max_area") then
      integer(parent,v[2],o[v[1]],{cc="budget",key=v[1]})
    end
  end
  label(parent,F.area_note,W.DIM,w)
  label(parent,"主体面积上限留空时自动估算。可用加速设备由本机编译服务决定。",W.DIM,w)
end
local pages={layout=layout,inputs=inputs,devices=devices,stock=stock,search=search}
function F.draw(parent,c,w)
  if not c.devices then init(c) end
  pages[c.tab](parent,c,w)
end

function F.accept(parent,c)
  local choices={}
  local chest=(c.tab=="report" and c.delivery or c.form.settings.delivery)=="chest"
  for _,k in ipairs(c.accepts) do
    if k=="static" or (not chest and not c.form.objectives and k==(c.form.startup and "cold" or "warm")) then
      choices[#choices+1]={k,k=="static" and "静态复核" or k=="cold" and "FB 冷启动" or "FB 热启动"}
    end
  end
  if chest or c.form.objectives then c.accept="static" end
  local picker=select_one(parent,nil,choices,c.accept,{cc="accept"})
  if #choices==1 then
    picker.tooltip=c.form.objectives and "设备直接交付按实装产能静态复核。" or chest and "入箱交付仅支持静态复核。" or "本机后端未启用独立的 FB 实测环境。"
  end
end

function F.change(c,e)
  local t=e.tags
  local a,k=t.cc,t.key
  local value=t.values and t.values[e.selected_index]
  local f=c.form.settings
  local refresh=false
  if a=="device" then c.devices[k][t.name]=e.state or nil
  elseif a=="single" then c.devices[k]={[value]=true}
  elseif a=="limit" then f.limit=tonumber(e.text)
  elseif a=="input_limit" then c.limits[k]=e.text~="" and e.text or nil
  elseif a=="freshness" then c.freshness[k]=e.text~="" and e.text or nil
  elseif a=="reliability" then c.reliability=e.text
  elseif a=="horizon" then c.horizon=e.text
  elseif a=="machines" then f.fixed_machines=value=="fixed" refresh=true
  elseif a=="optimize_beacons" then f.optimize_beacons=e.state
  elseif a=="budget" then f.optimization[k]=tonumber(e.text)
  elseif a=="adjustable" then
    f.adjustable=e.state
    -- Keep the user at the same position in a long modded catalogue.
    local by_name={}
    for _,v in ipairs(c.form.options.arms) do by_name[v.name]=v end
    for _,box in pairs(e.parent.parent.children) do
      if box.tags.cc=="device" and box.tags.key=="arms" then
        device_text(box,by_name[box.tags.name],f.adjustable)
      end
    end
  elseif a=="feedback" then f.optimization.feedback=e.state
  elseif a=="optimization" then f.optimization[k]=value refresh=k=="mode"
  elseif a=="automatic" then
    f.optimization[k]=e.state refresh=true
    if k=="auto_limit" and e.state then preferences(c.index).limit=nil end
  elseif a=="setting" then
    f[k]=value~="" and value or nil
    if k=="delivery" and value=="chest" then f.regulation="off" c.accept="static" end
    refresh=k=="delivery" or k=="input_layout"
  elseif a=="edge" then
    local edge=value:match("^(%a+)")
    c.rules[k]=edge and {edge=edge,through=value:sub(-1)=="+" or nil} or nil
    e.parent.parent.edge_hint.caption=edge_hint(c.rules)
  elseif a=="inventory" then
    c.inventory=e.state
    if c.inventory then f.fixed_machines=true end
    refresh=true
  elseif a=="minimum" then c.stock[k].minimum=tonumber(e.text)
  elseif a=="outlet_minimum" then
    f.outlet_reserves=f.outlet_reserves or {}
    f.outlet_reserves[k]=tonumber(e.text)
    if not next(f.outlet_reserves) then f.outlet_reserves=nil end
  elseif a=="consumer" then c.stock[k].chosen[t.name]=e.state or nil refresh=true
  elseif a=="accept" then c.accept=value end
  local p=preferences(c.index)
  if a=="device" or a=="single" then p.devices[k]=c.devices[k]
  elseif a=="adjustable" then p.adjustable=f.adjustable
  elseif a=="optimization" and k=="shape" then p.shape=value
  elseif a=="limit" and f.limit and f.limit>=1 and f.limit<=32 then p.limit=f.limit end
  return refresh
end

function F.settings(c)
  local f=c.form.settings
  if not f.limit and not f.optimization.auto_limit then error("请填写每组机器上限。",0) end
  local search={}
  for k,v in pairs(f.optimization) do search[k]=v end
  for _,v in ipairs(budgets) do
    local k=v[1]
    if (k=="workers" and search.auto_workers) or (k~="workers" and k~="seed" and k~="max_area" and search.mode=="auto") then search[k]=nil
    elseif k~="max_area" and not search[k] then error("请填写"..v[2].."。",0) end
  end
  local out={optimization=search,limit=f.limit,fixed_machines=f.fixed_machines,optimize_beacons=f.optimize_beacons,
    outlet_reserves=f.outlet_reserves,
    delivery=f.delivery,surplus_output=f.surplus_output,startup_mode=f.startup_mode,adjustable=f.adjustable,regulation=f.regulation,signals=f.signals,input_tier=f.input_tier,
    input_layout=f.input_layout,allowed_devices={},input_rules=next(c.rules) and c.rules or nil}
  if f.reliability then
    local percent=tonumber(c.reliability)
    if not percent or percent<=0 or percent>=100 then error("冷启动成功概率须大于 0 且小于 100%。",0) end
    out.reliability=percent/100
  end
  if f.risk_horizon then
    local seconds=tonumber(c.horizon)
    if not seconds or seconds<1 or seconds>86400 or seconds%1~=0 then error("库存评估时长须为 1 到 86400 秒的整数。",0) end
    out.risk_horizon=seconds
  end
  for k,text in pairs(c.freshness) do
    local value=tonumber(text)
    if not value or value<=0 or value>100 then error("入口新鲜度应大于 0 且不超过 100%。",0) end
    out.freshness=out.freshness or {}
    out.freshness[k]=value/100
  end
  if next(c.limits) or f.input_limits then
    out.input_limits={}
    for k,text in pairs(c.limits) do
      local q=tonumber(text)
      if not q or q<=0 or q==math.huge then error(k.." 每秒进料上限需大于零，留空表示不限。",0) end
      out.input_limits[k]=q
    end
  end
  for _,group in ipairs(groups) do
    local k=group[1]
    if used(c,k) then
      local names={}
      for _,v in ipairs(c.form.options[k]) do
        if c.devices[k][v.name] then names[#names+1]=v.name end
      end
      if #names==0 then error("请至少选择一种"..group[2].."。",0) end
      out.allowed_devices[k]=names
    end
  end
  if c.inventory then
    out.reserves={}
    for _,fluid in ipairs(keys(c.stock)) do
      local r=c.stock[fluid]
      if next(r.chosen) then
        if not r.minimum then error("请填写 "..fluid.." 的储罐读数下限。",0) end
        local consumers={}
        for _,v in ipairs(c.form.consumers[fluid]) do
          if r.chosen[v.id] then consumers[#consumers+1]=v.id end
        end
        out.reserves[#out.reserves+1]={fluid=fluid,minimum=r.minimum,consumers=consumers}
      end
    end
    if #out.reserves==0 then error("请选择至少一道可以消耗余量的工序。",0) end
  end
  return out
end
return F
