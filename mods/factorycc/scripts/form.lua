local Locale=require("scripts.locale")
return Locale.view(function(tr,lang)
  -- The backend supplies both the installed catalogue and initial choices.
  -- Only explicit hardware and layout preferences follow the player across
  -- plans. Flow, feed rules and production choices belong to a single snapshot.
  local W=require("scripts.widgets")[lang]
  local row,label,title,number=W.row,W.label,W.title,W.number
  local F={area_note=tr("计算主体面积时，先排除每个物品入口专用的两个地下带端点和常量运算器，再取其余全部实体的外接矩形。电杆和其他功能设施都计入。","Main area is the bounding rectangle of all entities except the two underground belt ends and constant combinator dedicated to each item inlet. Poles and all other equipment count.")}
  local groups={
    {"belts",tr("传送带与配套地下带","Belts and matching underground belts"),true},{"arms",tr("机械臂","Inserters"),true},{"poles",tr("供电设施","Power supply"),true},
    {"buffers",tr("中转与缓冲箱","Transfer and buffer chests"),true},{"pumps",tr("泵","Pumps")},
    {"chests",tr("成品箱","Output chests")},{"pipes",tr("管道","Pipes")},{"buried_pipes",tr("地下管道","Pipes to ground")},{"tanks",tr("读数储罐","Monitored tanks")}
  }
  local shapes={{"auto",tr("自动紧凑","Auto compact")},{"tall",tr("瘦高    1 ∶ 2","Tall    1 ∶ 2")},{"portrait",tr("偏高    2 ∶ 3","Portrait    2 ∶ 3")},
    {"square",tr("正方    1 ∶ 1","Square    1 ∶ 1")},{"landscape",tr("偏宽    3 ∶ 2","Landscape    3 ∶ 2")},{"wide",tr("矮胖    2 ∶ 1","Wide    2 ∶ 1")}}
  local edges={{"",tr("自动安排","Auto")},{"left",tr("从左侧进料","From left")},{"right",tr("从右侧进料","From right")},{"top",tr("从上侧进料","From top")},{"bottom",tr("从下侧进料","From bottom")},
    {"left+",tr("左进右出 · 贯通","Left → right")},{"right+",tr("右进左出 · 贯通","Right → left")},{"top+",tr("上进下出 · 贯通","Top → bottom")},{"bottom+",tr("下进上出 · 贯通","Bottom → top")}}
  local budgets={{"workers",tr("CPU 线程","CPU threads")},{"islands",tr("独立起点","Starts")},{"rounds",tr("迭代轮数","Rounds")},{"samples",tr("每轮样本","Samples/round")},
    {"passes",tr("内循环上限","Inner limit")},{"seed",tr("随机种子","Seed")},{"max_area",tr("主体面积上限（格，可留空）","Area limit (tiles, optional)")}}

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
    if k=="buffers" then return #c.form.options.buffers>0 end
    if k=="pumps" or k=="tanks" then
      local manual=c.form.settings.outlet_reserves or {}
      for key,v in pairs(c.form.outlet_rules or {}) do
        if v.kind=="fluid" and (v.automatic>0 or manual[key]) then return true end
      end
      for _,charge in ipairs(c.form.startup or {}) do if charge.kind=="fluid" then return true end end
    end
    if k=="pumps" then
      return c.form.boundary_fluids and #c.form.options.pumps>0
    end
    if k=="tanks" then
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
  local function select_devices(c)
    local d=c.form
    local f=d.settings
    local profile=c.home_devices
    for _,other in ipairs(d.device_profiles or {}) do
      for _,world in ipairs(other.worlds) do if world==f.planet then profile=other end end
    end
    d.options,d.defaults,d.rejected=profile.options,profile.defaults,profile.rejected
    local saved=preferences(c.index).devices
    c.devices={}
    for _,group in ipairs(groups) do
      local k=group[1]
      local initial=profile==c.home_devices and f.allowed_devices[k] or nil
      local selected=saved[k] or set(initial or d.defaults[k] or {})
      c.devices[k]={}
      for _,v in ipairs(d.options[k]) do
        if selected[v.name] then c.devices[k][v.name]=true end
      end
    end
  end
  local function init(c)
    local d=c.form
    local f=d.settings
    local p=preferences(c.index)
    if p.shape then f.optimization.shape=p.shape end
    if p.limit then f.limit=p.limit f.optimization.auto_limit=false end
    if f.adjustable~=nil and p.adjustable~=nil then f.adjustable=p.adjustable end
    c.home_devices={options=d.options,defaults=d.defaults,rejected=d.rejected}
    select_devices(c)
    c.rules=f.input_rules or {}
    c.limits={}
    c.grades={}
    for k,g in pairs(c.form.quality_groups or {}) do c.grades[k]=g.selected end
    c.show_grades=f.material_qualities~=nil
    c.sort_qualities=f.sort_qualities==true
    c.stacks={}
    for k,q in pairs(f.stack_multipliers or {}) do c.stacks[k]=tostring(q) end
    c.layers={}
    for k,q in pairs(f.belt_stacks or {}) do c.layers[k]=tostring(q) end
    c.show_stacks=next(c.stacks)~=nil or next(c.layers)~=nil
    c.freshness={}
    c.reliability=f.reliability and tostring(f.reliability*100)
    c.tile_work=tostring(f.tile_work or 0)
    c.inventory_recovery=tostring(100*(f.inventory_recovery or 1))
    c.production_horizon=f.production_horizon and tostring(f.production_horizon)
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
    label(parent,(tr("计划  %d / %d 台机器    %d 道工序    %d 种物料    %d 条依赖    %d 个机器端口","Machines  %d / %d    Steps  %d    Materials  %d    Dependencies  %d    Ports  %d"))
      :format(g.machines,g.machine_limit,g.steps,g.nets,g.edges,g.machine_ports),W.BLUE,w).tooltip=
      tr("每对有供需关系的工序按方向计一次。端口按各工序的计划台数展开，含燃料。机器本身占地 ","Each directed pair of supplying and consuming steps counts once. Ports include fuel and count every planned machine. Machines occupy ")..g.machine_area..tr(" 格，未计物流和供电。"," tiles before transport and power.")
    select_one(parent,tr("厂区外形","Shape"),shapes,o.shape or "auto",{cc="optimization",key="shape"})
    if c.form.eligible_planets and #c.form.eligible_planets>1 then
      local locations={}
      for _,k in ipairs(c.form.eligible_planets) do
        locations[#locations+1]={k,game.planets[k].prototype.localised_name}
      end
      select_one(parent,tr("生产星球","Production planet"),locations,f.planet,{cc="setting",key="planet"})
      label(parent,tr("FP 没有导出地区。请核对按工序和设备筛选出的星球。","FP omitted the location. Check the planet selected from those that support all steps and machines."),W.DIM,w)
    end
    select_one(parent,tr("生产设备","Machines"),{{"fixed",tr("固定机器、插件和配方","Keep machines, modules, recipes")},{"resize",tr("按交付量重算台数","Resize to meet targets")}},
      f.fixed_machines and "fixed" or "resize",{cc="machines"}).enabled=not (c.inventory or c.form.startup)
    if f.optimize_beacons~=nil then
      parent.add{type="checkbox",caption=tr("自动优化插件塔覆盖","Optimize beacon coverage"),state=f.optimize_beacons,tags={cc="optimize_beacons"}}
      label(parent,tr("按实测速度分配每台机器的负载。允许重算设备时同时优化机数。关闭后每台保持规划覆盖数，仍可共用塔。","Assign load by measured speed. When resizing is allowed, optimize machine counts too. When disabled, each machine keeps the planned coverage and can still share beacons."),W.DIM,w)
    end
    for k,q in pairs(c.form.objectives or {}) do
      if k=="custom-electric-power" then
        local g=c.form.power_balance
        label(parent,{"",tr("FP 总发电 ","FP generation "),W.service_rate(k,g.internal+q-g.import),
          tr("    自用 ","    On-site load "),W.service_rate(k,g.internal),tr("    净外送 ","    Net export "),W.service_rate(k,q)},W.BLUE,w)
      else
        label(parent,{"",title("entity",k),"   ",W.service_rate(k,q),tr("    由设备直接交付","    Delivered by machines")},W.BLUE,w)
      end
    end
    local products=next(c.form.targets)~=nil
    if products then
      select_one(parent,tr("实物交付","Delivery"),{{"belt",tr("传送带或管道","Belts or pipes")},{"chest",tr("成品箱","Output chests")}},f.delivery,{cc="setting",key="delivery"})
    end
    if next(c.form.surplus or {}) then
      select_one(parent,tr("副产物出口","Byproducts"),{{"",tr("随成品交付","With products")},{"top-right",tr("右上角集中外排","Group at top right")},{"bottom-right",tr("右下角集中外排","Group at bottom right")}},
        f.surplus_output or "",{cc="setting",key="surplus_output"})
      label(parent,tr("集中外排只送出厂内用剩的量。请在厂外持续接收，避免堵塞。","Only excess byproducts leave via grouped outlets. Keep collecting them to prevent backups."),W.DIM,w)
    end
    if next(c.form.outlet_rules or {}) then
      label(parent,tr("厂内优先 · 外排保留量","Prioritize internal use · Discharge reserve"),W.GOLD,w)
      label(parent,tr("留空时，只为回流物料自动保留库存。普通物料可直接供给下游并外送余量。填写数量后，外送时会保留指定库存。","Leave blank to reserve stock only for recirculating materials. Other products can feed machines directly and send the remainder out. Enter an amount to keep that much stock before dispatch."),W.DIM,w)
      for _,key in ipairs(keys(c.form.outlet_rules)) do
        local v=c.form.outlet_rules[key]
        local e=integer(parent,title(v.kind,key),f.outlet_reserves and f.outlet_reserves[key],{cc="outlet_minimum",key=key})
        label(e.parent,v.automatic>0 and tr("自动 ","Auto ")..number(v.automatic) or tr("默认不保留","No default reserve"),W.DIM)
      end
    end
    select_one(parent,tr("信号网络","Circuits"),{{"none",tr("无信号","None")},{"minimal",tr("最少信号","Minimal")},{"auto",tr("自动","Auto")},{"strong",tr("强控制","Strict")}},f.signals,
      {cc="setting",key="signals"})
    label(parent,tr("无信号要求纯物理分配。最少信号优先减少红绿线。自动平衡抢料，强控制还会检查上游分支。原料充足时放开抓取。","None uses physical splits. Minimal reduces circuit wires. Auto balances competing demands. Strict also checks upstream branches. Inserters run freely when supply is ample."),W.DIM,w)
    select_one(parent,tr("末端限产","Output limit"),{{"off",tr("关闭","Off")},{"quota",tr("按完工脉冲限产","By completion pulses")}},f.regulation,
      {cc="setting",key="regulation"}).enabled=products and f.delivery~="chest"
    label(parent,tr("编译器在满足生产计划的方案中，综合比较主体面积与建造工时。","FactoryCC weighs main area and construction work among layouts that meet the plan."),W.DIM,w)
    select_one(parent,tr("搜索参数","Search settings"),{{"auto",tr("自动","Auto")},{"manual",tr("手动 · 搜索页","Manual · Search tab")}},o.mode,{cc="optimization",key="mode"})
    if o.mode=="auto" then
      select_one(parent,tr("编译强度","Search intensity"),{{"quick",tr("快速 · 32 次","Quick · 32 tries")},{"standard",tr("标准 · 128 次","Standard · 128 tries")},{"fine",tr("精细 · 256 次","Thorough · 256 tries")}},o.intensity,{cc="optimization",key="intensity"})
    end
    parent.add{type="checkbox",caption=tr("自动选择 CPU 线程数","Choose CPU threads automatically"),state=o.auto_workers,tags={cc="automatic",key="auto_workers"}}
    if not o.auto_workers then integer(parent,tr("CPU 线程","CPU threads"),o.workers,{cc="budget",key="workers"}) end
    parent.add{type="checkbox",caption=tr("自动选择每组机器上限","Choose group size automatically"),state=o.auto_limit,tags={cc="automatic",key="auto_limit"}}
    if not o.auto_limit then integer(parent,tr("每组机器上限","Machines per group"),f.limit,{cc="limit"}) end
    label(parent,c.form.startup and tr("启动投料按计划中的固定机数配置。","Initial charges use the plan's fixed machine counts.")
      or c.inventory and tr("库存分流启用时保留计划中的设备和加工量。","Inventory splitting keeps planned machines and throughput.")
      or f.fixed_machines and tr("保留本次导入的机器、插件、燃料及计划加工量。","Keep imported machines, modules, fuel and throughput.")
      or tr("按交付量重算台数，遵守已填写的原料上限。","Resize to meet delivery targets within the specified input limits."),W.DIM,w)
  end
  local function edge_hint(rules)
    local axis
    for _,r in pairs(rules) do
      if r.through then
        local side=(r.edge=="left" or r.edge=="right") and "horizontal" or "vertical"
        if axis and axis~=side then return tr("贯通带需要沿同一方向拼接，请统一选择左右或上下。","All through belts must share one axis. Choose horizontal or vertical.") end
        axis=side
      end
    end
    if not axis then return tr("物品带可从对面接续下一座。贯通时按整条带的运量计算理论拼接座数。","Item belts can continue into the next factory. The full belt capacity sets the theoretical number of copies.") end
    for _,r in pairs(rules) do
      if not r.through and ((r.edge=="left" or r.edge=="right")==(axis=="horizontal")) then
        return tr("普通入口会被拼接面遮挡，请改为自动安排，或选择另外两侧。","Tiling blocks a regular inlet. Use Auto or choose one of the other two sides.")
      end
    end
    return (axis=="horizontal" and tr("左右","Horizontal") or tr("上下","Vertical"))..tr("拼接，其他入口应避开拼接面。具体位置和理论座数在编译后显示。"," tiling. Keep other inlets off the joining sides. The result shows positions and the theoretical copy count.")
  end
  function F.startup_reason(parent,sources,w)
    local seen={}
    for _,v in ipairs(sources or {}) do
      if not seen[v.stock] then
        seen[v.stock]=true
        label(parent,{"",tr("","When "),title(v.fluid and "fluid" or "item",v.stock),v.stop_at and tr(" 库存达到 "," reaches ")..v.stop_at or tr(" 库存达到上限"," reaches its limit"),
          tr(" 时会暂停联产，首批原料可能攒不齐。请按标记投料一次。",", joint production stops and startup may stall. Add the marked charge once.")},W.DIM,w)
      end
    end
  end
  local function inputs(parent,c,w)
    local f=c.form.settings
    if f.reliability then
      local holder=field(parent,tr("冷启动成功概率（%）","Cold start success (%)"))
      holder.add{type="textfield",numeric=true,allow_decimal=true,allow_negative=false,
        text=c.reliability,tags={cc="reliability"}}.style.width=130
    end
    if f.space_preference then
      select_one(parent,tr("建设偏好","Construction preference"),{
        {"resources",tr("节省资源","Save materials")},{"balanced",tr("均衡","Balanced")},
        {"compact",tr("节省空间","Save space")},{"custom",tr("自定义地价","Custom land price")}},
        f.space_preference,{cc="setting",key="space_preference"})
      if f.space_preference=="custom" then
        field(parent,tr("每格等效工时（秒）","Machine-seconds per tile")).add{type="textfield",numeric=true,
          allow_decimal=true,allow_negative=false,text=c.tile_work,tags={cc="tile_work"}}.style.width=130
      end
      field(parent,tr("在途物资回收率（%）","In-transit stock recovered (%)")).add{type="textfield",numeric=true,
        allow_decimal=true,allow_negative=false,text=c.inventory_recovery,tags={cc="inventory_recovery"}}.style.width=130
    end
    if f.production_horizon then
      integer(parent,tr("预计每次连续生产时长（秒）","Expected time per run (s)"),c.production_horizon,{cc="production_horizon"})
    end
    if f.risk_horizon then
      integer(parent,tr("持续生产库存评估时长（秒）","Inventory assessment (s)"),c.horizon,{cc="horizon"})
    end
    for _,stock in ipairs(keys(c.form.accumulation or {})) do
      local v=c.form.accumulation[stock]
      label(parent,{"",tr("自动积累 ","Auto-accumulate "),title("item",v.material)," × ",v.batch,tr("。初始设置 ",". At the initial setting of "),v.target*100,
        tr("% 时为 ","%, reserve space for "),title("item",stock),tr(" 预留至少 "," · at least "),v.required,tr(" 件空间。更改概率后按新值编译。"," slots. The compiler recalculates the buffer when you change the probability.")},W.BLUE,w)
    end
    if c.form.startup then
      local boxes=false
      label(parent,tr("一次性启动投料","One-time startup charge"),W.GOLD)
      for _,v in ipairs(c.form.startup) do
        if v.kind=="item" then
          boxes=true
          F.startup_reason(parent,v.blocked_sources,w)
          if v.shared then
            label(parent,{"",title("item",v.material),"    ",v.machines,tr(" 台机器共用回收带，每段带头放 "," machines share a return belt. Add "),v.count,tr(" 件。箱数和位置见编译报告。"," items at each belt start. The result shows chest counts and positions.")},W.BLUE,w)
          else
            label(parent,{"",title("item",v.material),"    ",v.machines,tr(" 个箱，每箱 "," chests × "),v.count,tr(" 件，合计 "," items, total "),v.count*v.machines,tr(" 件。"," items.")},W.BLUE,w)
          end
        else
          F.startup_reason(parent,v.blocked_sources,w)
          label(parent,{"",title("fluid",v.material),tr("    独立入口，","    Separate inlet, "),number(v.temperature),tr(" °C。回路在制量 "," °C. Loop work in progress: "),number(v.working),tr("，另留 ",", plus a reserve of "),number(v.margin),tr("。请持续供液到自动停泵。标记是罐内读数，实际投料还包括管网与机器存量。",". Supply fluid until the pump stops automatically. The marker counts only the tank. Actual input also fills pipes and machines.")},W.BLUE,w)
        end
      end
      for _,g in ipairs(c.form.liquid_guards or {}) do
        label(parent,{"",title("fluid",g.fluid),tr("    回流优先，罐存高于 ","    Returns first. Above a tank level of "),number(g.minimum),tr(" 后才开启回路外的 ",", enable "),#g.consumers,tr(" 道工序。"," steps outside the loop.")},W.DIM,w)
      end
      if boxes then
        select_one(parent,tr("启动箱","Startup chest"),{{"manual",tr("所选缓冲箱 · 手动放入","Selected buffer chest · manual")},{"request",tr("申请箱 · 独立物流网","Requester · isolated network")}},f.startup_mode,{cc="setting",key="startup_mode"})
      end
    end
    select_one(parent,tr("原料入口","Inlets"),{{"distributed",tr("分散输入 · 就近供货","Distributed · nearby")},{"centralized",tr("集中输入 · 同料并排","Grouped · same material")},
      {"mixed",tr("允许混料 · 左右分带","Allow mixed inlets · one item per lane")}},
      f.input_layout,{cc="setting",key="input_layout"})
    local speeds={{0,tr("按允许带组选择","From allowed belts")}}
    local seen={[0]=true}
    local function offer(speed)
      if speed and not seen[speed] then
        speeds[#speeds+1]={speed,number(speed)..tr(" / 秒"," / s")}
        seen[speed]=true
      end
    end
    for _,belt in ipairs(c.form.options.belts) do offer(belt.speed) end
    offer(f.input_speed)
    select_one(parent,tr("单条入口带速上限","Inlet belt speed limit"),speeds,
      f.input_speed,{cc="setting",key="input_speed"})
    label(parent,f.input_layout=="centralized" and tr("同料入口并排，同种物品按入口均分需求。同侧不同原料组之间至少留两格。","Inlets for the same item sit together and split demand evenly. Different groups on the same edge are at least two tiles apart.")
      or f.input_layout=="mixed" and tr("允许两种原料从同一条带进入。按带子前进方向区分左右，入口标识依次列出左、右原料。","Two materials may share an inlet. Facing the direction of travel, supply the first signal on the left and the second on the right.")
      or tr("允许同种原料由多个入口供给不同机列。","Multiple inlets can feed the same material to different rows."),W.DIM,w)
    label(parent,tr("规划用量仅供参考。右栏填写每秒上限，留空不限。同料共用上限，贯通带只计本厂取用量。","Planned rates are for reference. Enter a shared limit per second on the right or leave blank for unlimited supply. Through belts count only local use."),W.DIM,w)
    for _,k in ipairs(keys(c.form.supplies)) do
      local n=c.form.supplies[k]
      local rule=c.rules[k]
      local value=rule and rule.edge..(rule.through and "+" or "") or ""
      local r=field(parent,{"",title(n.kind,k),n.consumption_target and tr("  净消耗目标 ","  Net intake target ") or "  ",number(n.supply)," /s"})
      select_one(r,nil,edges,value,{cc="edge",key=k},n.kind=="item" and #edges or 5)
      local limit=r.add{type="textfield",numeric=true,allow_decimal=true,allow_negative=false,
        text=c.limits[k] or "",tags={cc="input_limit",key=k},tooltip={"",title(n.kind,k),tr(" 每秒进料上限，留空不限"," input limit per second, blank for unlimited")}}
      limit.style.width=110
      if n.spoil then
        local holder=field(parent,{"",title("item",k),tr(" 入口新鲜度（%）"," inlet freshness (%)")})
        local fresh=holder.add{type="textfield",numeric=true,allow_decimal=true,allow_negative=false,
          text=c.freshness[k] or "",tags={cc="freshness",key=k},tooltip=tr("选填 0 到 100 之间的正数。留空时报告比较不同新鲜度。","Optional. Enter a value above 0 and up to 100. Leave blank to compare freshness levels in the report.")}
        fresh.style.width=110
      end
    end
    label(parent,edge_hint(c.rules),W.DIM,w).name="edge_hint"
    if c.form.quality_sorting then
      parent.add{type="checkbox",caption=tr("按品质分开交付（传送带）","Separate outputs by quality (belts)"),
        state=c.sort_qualities,tags={cc="sort_qualities"}}.enabled=c.form.settings.delivery=="belt"
    end
    if c.form.quality_groups then
      parent.add{type="checkbox",caption=tr("物料与配方品质","Material and recipe quality"),state=c.show_grades,tags={cc="show_grades"}}
      if c.show_grades then
        label(parent,tr("共用配方品质的物料一起选择，研究中心可逐种选择科技包品质。研究目标保持不变。","Linked items share recipe quality. Choose lab pack quality independently. Research targets stay fixed."),W.DIM,w)
        for _,k in ipairs(keys(c.form.quality_groups)) do
          local g=c.form.quality_groups[k]
          local choices={}
          for _,q in ipairs(g.choices) do choices[#choices+1]={q,title("quality",q)} end
          local caption={"",title("item",k)}
          if #g.items>1 then caption[#caption+1]="  +"..(#g.items-1) end
          local e=select_one(parent,caption,choices,c.grades[k],{cc="material_grade",key=k})
          e.enabled=not g.locked
          if #g.items>1 then
            local names={}
            for _,id in ipairs(g.items) do names[#names+1]=id end
            e.tooltip=table.concat(names,", ")
          end
        end
      end
    end
    if c.form.stacks then
      parent.add{type="checkbox",caption=tr("物品堆叠与传送带层数","Inventory and belt stacks"),state=c.show_stacks,tags={cc="show_stacks"}}
      if c.show_stacks then
        label(parent,tr("留空使用实测值。倍数作用于所示基数，模组独有物品以实测值为基数。皮带层数另计。","Blank uses the measured limit. Multipliers use the base shown. Mod-only items use their measured size as the base. Belt layers are separate."),W.DIM,w)
        local cap=c.form.belt_stack_limit or 1
        if cap>1 then
          label(parent,tr("带上默认单层。入口须按所填层数供料，厂内放料须允许使用堆叠机械臂。","Belts default to one layer. Supply the specified layers at the inlet. Internal deposits require an enabled stack inserter."),W.DIM,w)
        end
        for _,k in ipairs(keys(c.form.stacks)) do
          local info=c.form.stacks[k]
          local r=field(parent,title("item",k))
          label(r,info.base.." × ",W.DIM)
          local box=r.add{type="textfield",numeric=true,allow_decimal=true,allow_negative=false,
            text=c.stacks[k] or "",tags={cc="stack_multiplier",key=k},tooltip=tr("每格堆叠倍数，留空自动","Slot multiplier, blank for automatic")}
          box.style.width=74
          label(r,tr("上限 ","Max ")..info.measured,W.DIM)
          if cap>1 then
            label(r,tr("带上层数 1–","Belt layers 1–")..cap,W.DIM)
            r.add{type="textfield",numeric=true,allow_decimal=false,allow_negative=false,
              text=c.layers[k] or "",tags={cc="belt_layers",key=k},tooltip=tr("留空为单层","Blank means one layer")}.style.width=52
          end
        end
      end
    end
  end
  local function description(v,adjustable)
    if v.kind=="belt" then return number(v.speed)..tr("/s  ·  地下跨度 ","/s  ·  Span ")..v.span..(v.splitter and tr("  ·  可分流","  ·  Can split") or "") end
    if v.kind=="pole" then return v.size[1].." × "..v.size[2]..tr("  ·  供电半径 ","  ·  Supply radius ")..v.radius..tr("  ·  线长 ","  ·  Wire reach ")..v.wire end
    if v.kind=="arm" then
      local reach=adjustable and v.adjustment and tr("可达 ","Reach ")..v.adjustment or tr("固定 ","Fixed ")..W.count(v.reach," 格","tile")
      return reach..tr("  ·  抓取 ","  ·  Hand ")..v.hand.."  ·  "..number(v.rotation*21600)..tr("°/秒  ·  ","°/s  ·  ")..number(v.watts/1000).." kW"..(v.full and tr("  ·  满手再转运","  ·  Waits for a full hand") or "")..((v.belt_stack or 1)>1 and tr("  ·  带上层数 ","  ·  Belt layers ")..v.belt_stack or "")
    end
    if v.kind=="pipe-to-ground" then return tr("地下跨度 ","Underground span ")..v.span end
    if v.kind=="tank" then return tr("容量 ","Capacity ")..number(v.volume)..tr("  ·  信号线长 ","  ·  Circuit reach ")..v.wire end
    if v.kind=="startup-pump" then return number(v.per_tick*60).."/s  ·  "..number(v.watts/1000).." kW" end
    if v.kind=="chest" or v.kind=="startup-box" then return v.size[1].." × "..v.size[2].."  ·  "..W.count(v.slots," 槽","slot") end
    return tr("四向连接","Four-way")
  end
  local function device_tip(v,adjustable)
    local tip=v.name..(v.tunnel and "   "..v.tunnel or "")..(v.splitter and "   "..v.splitter or "")
    if v.kind=="arm" then
      tip=tip..tr("\n默认臂长 ","\nDefault reach ")..W.count(v.reach," 格","tile")..tr("，伸缩 ",", extension ")..number(v.extension*60)..tr(" 格/秒。"," tiles/s.")
      if adjustable and v.adjustment then
        tip=tip.."\n"..tr("可达 ","Reach ")..v.adjustment..(v.vectors.offset and tr(" · 可调落点"," · Adjustable drop") or tr(" · 默认落点"," · Default drop"))..tr("。格数按最外圈计算。",". Distance counts the outermost ring.")
      end
      tip=tip..tr("\n旋转与伸缩同时进行。实际搬运量还受供料、带速和抓取量影响。","\nRotation and extension happen together. Throughput also depends on supply, belt speed and hand size.")
    end
    return tip
  end
  -- Keep the catalogue's model order and IDs. Prototype level, not the
  -- spelling of an ID, determines the position of a quality button.
  local function device_models(opts)
    local models,by_name={},{}
    for i,v in ipairs(opts) do
      local name=v.prototype or v.name
      if not by_name[name] then
        by_name[name]={name=name}
        models[#models+1]=by_name[name]
      end
      local model=by_name[name]
      model[#model+1]=i
    end
    if #models==#opts then return end
    for _,model in ipairs(models) do
      table.sort(model,function(a,b)
        local x=prototypes.quality[opts[a].quality or "normal"].level
        local y=prototypes.quality[opts[b].quality or "normal"].level
        if x==y then return a<b end
        return x<y
      end)
    end
    return models
  end
  local function device_text(box,v,adjustable)
    box.caption={"",title("entity",v.name),"    ",description(v,adjustable)}
    box.tooltip=device_tip(v,adjustable)
  end
  local function update_model(line,c,k)
    local adjustable=c.form.settings.adjustable
    local selected,n=nil,0
    for _,b in pairs(line.grades.children) do
      local v=c.form.options[k][b.tags.index]
      b.toggled=c.devices[k][v.name] or false
      if b.toggled then selected,n=v,n+1 end
      b.tooltip={"",title("entity",v.prototype or v.name)," · ",title("quality",v.quality or "normal"),
        "\n",description(v,adjustable),"\n",device_tip(v,adjustable)}
    end
    local text=""
    if n==1 then text=description(selected,adjustable)
    elseif n>1 then text=W.count(n," 档已选","quality selected","qualities selected") end
    line.details.caption=text
    line.details.tooltip=text
  end
  local function quality_rows(parent,c,k,models,multi,w)
    local list=W.col(parent)
    list.name="devices_"..k
    list.style.vertical_spacing=2
    local width=tr(190,218)
    for _,model in ipairs(models) do
      local line=row(list)
      local name=label(line,title("entity",model.name),nil,width)
      name.style.single_line=true
      name.tooltip=name.caption
      local cols=math.min(#model,math.floor((w-width-16)/32))
      local strip=line.add{type="table",name="grades",column_count=cols}
      strip.style.horizontal_spacing=0
      strip.style.vertical_spacing=0
      for _,i in ipairs(model) do
        local v=c.form.options[k][i]
        local b=strip.add{type="sprite-button",style="slot_button",sprite="quality/"..(v.quality or "normal"),
          tags={cc="device_grade",key=k,index=i,multi=multi}}
        b.style.size=32
      end
      local details=label(line,"",W.DIM)
      details.name="details"
      details.style.single_line=true
      details.style.maximal_width=w-width-16-cols*32
      update_model(line,c,k)
    end
  end
  local function devices(parent,c,w)
    for _,group in ipairs(groups) do
      local k,caption,multi=group[1],group[2],group[3]
      if used(c,k) then
        local opts=c.form.options[k]
        local models=device_models(opts)
        if #opts==0 then
          label(parent,tr("无可用","Unavailable: ")..caption,W.GOLD,w)
        elseif multi or models then
          local heading=row(parent)
          label(heading,caption,W.GOLD)
          if models then label(heading,multi and tr("品质可多选","Multiple qualities") or tr("单选","Choose one"),W.DIM) end
          if k=="arms" and c.form.settings.adjustable~=nil then
            heading.add{type="checkbox",state=c.form.settings.adjustable,tags={cc="adjustable"},
              caption=tr("启用可调取放","Enable adjustable inserters"),tooltip=tr("按队伍科技和各机型权限选择取放格，布局时一起考虑旋转角度、伸缩行程和落点。","Choose pickup and drop tiles within research and machine limits. Layout accounts for rotation, extension and drop position.")}
          end
          if models then
            quality_rows(parent,c,k,models,multi,w)
          else
            for _,v in ipairs(opts) do
              local e=parent.add{type="checkbox",state=c.devices[k][v.name] or false,tags={cc="device",key=k,name=v.name}}
              device_text(e,v,c.form.settings.adjustable)
              e.style.maximal_width=w
            end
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
      label(parent,tr("未参与搜索的设备","Excluded from search"),W.GOLD)
      for _,k in ipairs(keys(c.form.rejected)) do label(parent,k.."    "..c.form.rejected[k],W.DIM,w) end
    end
  end
  local function stock(parent,c,w)
    parent.add{type="checkbox",caption=tr("按储罐库存分流","Split by tank inventory"),state=c.inventory,tags={cc="inventory"}}
    label(parent,tr("勾选可以消耗余量的工序，填写储罐读数下限。只有读数高于下限时这些工序才工作。","Select steps that can use surplus and set a minimum tank level. These steps run only above that level."),W.DIM,w)
    if not c.inventory then return end
    local assigned={}
    for _,r in pairs(c.stock) do
      for id in pairs(r.chosen) do assigned[id]=true end
    end
    for _,fluid in ipairs(keys(c.stock)) do
      local r=c.stock[fluid]
      integer(parent,{"",title("fluid",fluid),tr("  保留线","  Reserve")},r.minimum,{cc="minimum",key=fluid}).enabled=next(r.chosen)~=nil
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
    local names={off=tr("关闭 · 直接详布","Off · detailed only"),cpu=tr("CPU 距离场","CPU distance field"),cuda=tr("CUDA 批量距离场","CUDA batch distances")}
    local choices={}
    for _,k in ipairs(c.guides) do choices[#choices+1]={k,names[k]} end
    select_one(parent,tr("粗布线","Coarse routing"),choices,o.guide,{cc="optimization",key="guide"})
    parent.add{type="checkbox",caption=tr("根据布线、供电和库存评估调整布局","Adjust layout using routing, power and inventory results"),state=o.feedback,tags={cc="feedback"}}
    if o.mode=="auto" then
      local g=c.form.graph
      label(parent,(tr("首轮参与评选。%d 道工序可分组，%d 种回流物料，每道工序最多 %d 种输入。实际参数见结果。","The first round counts. Groupable steps %d, loop materials %d, maximum inputs per step %d. See the result for actual settings."))
        :format(g.freedom.groupable_rows,g.constraints.return_materials,g.constraints.max_inputs),W.DIM,w)
    end
    for _,v in ipairs(budgets) do
      if v[1]~="workers" and (o.mode=="manual" or v[1]=="seed" or v[1]=="max_area") then
        integer(parent,v[2],o[v[1]],{cc="budget",key=v[1]})
      end
    end
    label(parent,F.area_note,W.DIM,w)
    label(parent,tr("主体面积上限留空时自动估算。可用加速设备由本机编译服务决定。","Blank area limits are estimated automatically. Acceleration options depend on the local compiler."),W.DIM,w)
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
        choices[#choices+1]={k,k=="static" and tr("静态复核","Static check") or k=="cold" and tr("FB 冷启动","FB cold start") or tr("FB 热启动","FB warm start")}
      end
    end
    if chest or c.form.objectives then c.accept="static" end
    local picker=select_one(parent,nil,choices,c.accept,{cc="accept"})
    if #choices==1 then
      picker.tooltip=c.form.objectives and tr("设备直接交付按实装产能静态复核。","Direct delivery uses a static check of installed capacity.") or chest and tr("入箱交付仅支持静态复核。","Chests support static verification only.") or tr("本机后端未启用独立的 FB 实测环境。","No isolated FactoryBench environment is enabled.")
    end
  end

  function F.change(c,e)
    local t=e.tags
    local a,k=t.cc,t.key
    local value=t.values and t.values[e.selected_index]
    local f=c.form.settings
    local refresh=false
    if a=="device" then c.devices[k][t.name]=e.state or nil
    elseif a=="device_grade" then
      local name=c.form.options[k][t.index].name
      local line=e.parent.parent
      if t.multi then
        c.devices[k][name]=not e.toggled or nil
        update_model(line,c,k)
      else
        c.devices[k]={[name]=true}
        for _,other in pairs(line.parent.children) do update_model(other,c,k) end
      end
    elseif a=="single" then c.devices[k]={[value]=true}
    elseif a=="limit" then f.limit=tonumber(e.text)
    elseif a=="input_limit" then c.limits[k]=e.text~="" and e.text or nil
    elseif a=="sort_qualities" then c.sort_qualities=e.state
    elseif a=="show_grades" then c.show_grades=e.state refresh=true
    elseif a=="material_grade" then c.grades[k]=value
    elseif a=="show_stacks" then c.show_stacks=e.state refresh=true
    elseif a=="belt_layers" then c.layers[k]=e.text~="" and e.text or nil
    elseif a=="stack_multiplier" then c.stacks[k]=e.text~="" and e.text or nil
    elseif a=="freshness" then c.freshness[k]=e.text~="" and e.text or nil
    elseif a=="reliability" then c.reliability=e.text
    elseif a=="tile_work" or a=="inventory_recovery" then c[a]=e.text
    elseif a=="production_horizon" then c.production_horizon=e.text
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
        if box.name=="devices_arms" then
          for _,line in pairs(box.children) do update_model(line,c,"arms") end
        elseif box.tags.cc=="device" and box.tags.key=="arms" then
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
      if k=="planet" then select_devices(c) end
      if k=="delivery" and value=="chest" then f.regulation="off" c.accept="static" end
      refresh=k=="delivery" or k=="input_layout" or k=="planet" or k=="space_preference"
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
    if a=="device" or a=="single" or a=="device_grade" then p.devices[k]=c.devices[k]
    elseif a=="adjustable" then p.adjustable=f.adjustable
    elseif a=="optimization" and k=="shape" then p.shape=value
    elseif a=="limit" and f.limit and f.limit>=1 and f.limit<=32 then p.limit=f.limit end
    return refresh
  end

  function F.settings(c)
    local f=c.form.settings
    if not f.limit and not f.optimization.auto_limit then error(tr("请填写每组机器上限。","Enter the maximum machines per group."),0) end
    local search={}
    for k,v in pairs(f.optimization) do search[k]=v end
    for _,v in ipairs(budgets) do
      local k=v[1]
      if (k=="workers" and search.auto_workers) or (k~="workers" and k~="seed" and k~="max_area" and search.mode=="auto") then search[k]=nil
      elseif k~="max_area" and not search[k] then error(tr("请填写","Enter ")..v[2]..tr("。","."),0) end
    end
    local out={planet=f.planet,optimization=search,limit=f.limit,fixed_machines=f.fixed_machines,optimize_beacons=f.optimize_beacons,
      outlet_reserves=f.outlet_reserves,
      delivery=f.delivery,surplus_output=f.surplus_output,startup_mode=f.startup_mode,adjustable=f.adjustable,regulation=f.regulation,signals=f.signals,input_speed=f.input_speed,
      input_layout=f.input_layout,allowed_devices={},input_rules=next(c.rules) and c.rules or nil}
    if f.delivery=="belt" and c.sort_qualities then out.sort_qualities=true end
    if f.reliability then
      local percent=tonumber(c.reliability)
      if not percent or percent<=0 or percent>=100 then error(tr("冷启动成功概率须大于 0 且小于 100%。","Cold start success must be greater than 0 and below 100%."),0) end
      out.reliability=percent/100
    end
    if f.space_preference then
      out.space_preference=f.space_preference
      local percent=tonumber(c.inventory_recovery)
      if not percent or percent<0 or percent>100 then error(tr("回收率须在 0% 到 100% 之间。","Enter a recovery rate from 0% to 100%."),0) end
      out.inventory_recovery=percent/100
      if f.space_preference=="custom" then
        out.tile_work=tonumber(c.tile_work)
        if not out.tile_work or out.tile_work<0 then error(tr("每格工时不能为负数。","Enter a nonnegative price per tile."),0) end
      end
    end
    if f.production_horizon then
      local seconds=tonumber(c.production_horizon)
      if not seconds or seconds<1 or seconds>2147483647 or seconds%1~=0 then error(tr("连续生产时长须为 1 到 2147483647 秒的整数。","Enter 1 to 2147483647 whole seconds per run."),0) end
      out.production_horizon=seconds
    end
    if f.risk_horizon then
      local seconds=tonumber(c.horizon)
      if not seconds or seconds<1 or seconds>86400 or seconds%1~=0 then error(tr("库存评估时长须为 1 到 86400 秒的整数。","Enter an assessment duration of 1 to 86400 whole seconds."),0) end
      out.risk_horizon=seconds
    end
    for k,q in pairs(c.grades) do
      if q~="normal" and not c.form.quality_groups[k].locked then
        out.material_qualities=out.material_qualities or {}
        out.material_qualities[k]=q
      end
    end
    for k,text in pairs(c.layers) do
      local v=tonumber(text)
      local cap=c.form.belt_stack_limit or 1
      if not v or v<1 or v>cap or v%1~=0 then
        error(k..tr(" 的带上层数须为整数，范围 1–"," requires whole belt layers in the range 1–")..cap,0)
      end
      if v>1 then
        out.belt_stacks=out.belt_stacks or {}
        out.belt_stacks[k]=v
      end
    end
    for k,text in pairs(c.stacks) do
      local v=tonumber(text)
      local info=c.form.stacks[k]
      local n=v and v*info.base
      if not n or n<1 or n>info.measured+1e-8 or math.abs(n-math.floor(n+0.5))>1e-8 then
        error(k..tr(" 每格数量须为正整数，游戏上限为 "," requires a whole number of items per slot, up to ")..info.measured,0)
      end
      out.stack_multipliers=out.stack_multipliers or {}
      out.stack_multipliers[k]=v
    end
    for k,text in pairs(c.freshness) do
      local value=tonumber(text)
      if not value or value<=0 or value>100 then error(tr("入口新鲜度应大于 0 且不超过 100%。","Inlet freshness must be greater than 0 and at most 100%."),0) end
      out.freshness=out.freshness or {}
      out.freshness[k]=value/100
    end
    if next(c.limits) or f.input_limits then
      out.input_limits={}
      for k,text in pairs(c.limits) do
        local q=tonumber(text)
        if not q or q<=0 or q==math.huge then error(k..tr(" 每秒进料上限需大于零，留空表示不限。"," input limit must be positive. Leave blank for unlimited supply."),0) end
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
        if #names==0 then error(tr("请至少选择一种","Choose at least one option for ")..group[2]..tr("。","."),0) end
        out.allowed_devices[k]=names
      end
    end
    if c.inventory then
      out.reserves={}
      for _,fluid in ipairs(keys(c.stock)) do
        local r=c.stock[fluid]
        if next(r.chosen) then
          if not r.minimum then error(tr("请填写 ","Enter the minimum tank level for ")..fluid..tr(" 的储罐读数下限。","."),0) end
          local consumers={}
          for _,v in ipairs(c.form.consumers[fluid]) do
            if r.chosen[v.id] then consumers[#consumers+1]=v.id end
          end
          out.reserves[#out.reserves+1]={fluid=fluid,minimum=r.minimum,consumers=consumers}
        end
      end
      if #out.reserves==0 then error(tr("请选择至少一道可以消耗余量的工序。","Select at least one step that can consume the surplus."),0) end
    end
    return out
  end
  return F
end)
