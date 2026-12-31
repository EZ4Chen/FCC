local Locale=require("scripts.locale")
local Technology=require("scripts.technology")
local Transport=require("scripts.transport")
return Locale.view(function(tr,lang)
  local C=require("scripts.client")
  local F=require("scripts.form")[lang]
  local W=require("scripts.widgets")[lang]
  local B={}
  local row,label,button,title,number=W.row,W.label,W.button,W.title,W.number
  local GOLD,DIM,GREEN,BLUE=W.GOLD,W.DIM,W.GREEN,W.BLUE
  local RED={1,0.55,0.45}
  local directions={left=tr("左","Left"),right=tr("右","Right"),top=tr("上","Top"),bottom=tr("下","Bottom")}
  local stages={hello=tr("正在连接本机后端","Connecting to the local backend"),prepare=tr("正在传输计划与设备目录","Transferring plan and equipment"),compile=tr("正在提交编译任务","Submitting compilation"),
    verify=tr("正在提交复核任务","Submitting verification"),blueprint=tr("正在接收蓝图","Receiving blueprint")}
  local pages={{"layout",tr("方案","Layout")},{"inputs",tr("原料入口","Inlets")},{"devices",tr("物流设备","Equipment")},
    {"stock",tr("库存分流","Inventory")},{"search",tr("搜索","Search")},{"report",tr("编译结果","Results")}}

  local function body_size(v)
    return tr("主体面积 ","Main area ")..v.body_area..tr(" 格（"," tiles (")..v.body_span[1].." × "..v.body_span[2]..tr("）",")")
  end
  local function full_size(v)
    return tr("完整布局 ","Full layout ")..v.width.." × "..v.height..tr("（"," (")..v.area..tr(" 格）"," tiles)")
  end

  local reasons={no_catalog=tr("快照缺少建造配方","Snapshot lacks construction recipes"),no_placement=tr("缺少放置物品","Missing placeable item"),quality=tr("品质未估价","Quality not priced"),no_supply=tr("未找到可用配方或采集路径","No available recipe or gathering route")}
  local function labor(cost,variable)
    if not cost.captured or not next(cost.raw) then return tr("未估价","Unpriced") end
    return number((variable and cost.variable_us or cost.total_us)/1000000)..tr(" 秒"," s")
  end
  local function quote(parent,m,w)
    local cost,b,p=m.construction,m.selection,m.rated_power
    local modes={none=tr("无信号","None"),minimal=tr("最少信号","Minimal"),auto=tr("自动","Auto"),strong=tr("强控制","Strict")}
    label(parent,tr("信号网络    ","Circuits    ")..modes[m.signals.mode]..tr("    红绿线 ","    Red/green wires ")..m.signals.links..tr(" 条",""),BLUE,w)
    local audit=m.signals.audit
    if audit and (audit.rated_direct_sources or 0)>0 then
      label(parent,tr("有 %d 处直插共用出料库存，仅校验额定流量。要控制缺料分配，请选强控制。",
        "%d shared direct outputs checked at rated flow only. Use Strict for shortage control."):format(
        audit.rated_direct_sources),GOLD,w)
    end
    if audit and (audit.quota_targets or 0)>0 then
      label(parent,tr("末端限产    %d 台由装机产能限制 · %d 台由完工脉冲限制",
        "Output limits    %d machines capped by capacity · %d by completion pulses"):format(
        audit.capacity_limited,audit.quota_targets-audit.capacity_limited),BLUE,w)
    end
    if m.topology and m.topology.holding_items then
      local t=m.topology
      label(parent,tr("物流估算    在途 ","Transport estimate    In transit ")..number(t.moving_items)
        ..tr(" 件 · 分支到料时间差折合 "," items · Branch delay equivalent ")..number(t.alignment_items)..tr(" 件"," items"),DIM,w)
    end
    if m.topology then
      local t=m.topology
      if (t.shared_belt_assets or 0)>0 then
        label(parent,tr("左右分料    两种进料共用 %d 个带实体，清单只计一次。",
          "Separate lanes    Two ingredients share %d belt entities. Each counts once."):format(t.shared_belt_assets),DIM,w)
      end
      if t.outage_fraction then
        label(parent,tr("单点停供    需求按剩余供给等比缩减后，线路造成的最大额外缺口占原需求 ",
          "One source offline    Worst extra shortfall after scaling demand to remaining supply    ")..number(t.outage_fraction*100).."%",DIM,w)
      end
      if (t.unprimed_fraction or 0)>0 then
        label(parent,tr("优先出口畅通时，需等待支路积料的需求占比最高为 ",
          "Demand that depends on a priority branch backing up    up to ")..number(t.unprimed_fraction*100).."%",DIM,w)
      end
    end
    local f=m.signals.feedback
    if f and f.components and f.components>0 then
      label(parent,(tr("局部反馈检查    %d 组回路 · 最长 %d tick · 响应符合预期 %d · 未判定 %d · 异常 %d",
        "Local feedback    %d loops · up to %d ticks · expected responses %d · inconclusive %d · unexpected %d")):format(
        f.components,f.max_ticks,f.observed,f.inconclusive,f.violations),f.violations>0 and RED or (f.inconclusive>0 and GOLD or BLUE),w)
    end
    if f and f.shortage then
      local x=f.shortage
      label(parent,tr("缺料检查    %d 条供料带 · 每条 %d 次单件到料 · 超出偏差范围 %d 条",
        "Shortage check    %d feeds · %d isolated item pulses per feed · %d outside tolerance"):format(
        x.feeds,x.arrivals,x.outside_envelope),x.outside_envelope>0 and GOLD or DIM,w)
      label(parent,tr("单件检查    未取走 %d 件 · 最长到达时间 %d tick",
        "Isolated items    %d unclaimed · longest travel %d ticks"):format(
        x.unclaimed,x.longest_transit_ticks),x.unclaimed>0 and GOLD or DIM,w)
    end
    label(parent,tr("布局用料 ","Layout materials ")..labor(cost,true)..tr("    全厂已估 ","    Factory estimate ")..labor(cost),BLUE,w)
    if b and b.economics then
      local e=b.economics
      local measured=b.effective_seconds~=nil
      label(parent,(measured and tr("动态评估","Dynamic estimate") or tr("静态估算","Static estimate"))
        ..tr("    有效生产 ","    Effective production ")..number(b.effective_seconds or b.estimated_effective_seconds)
        .." / "..number(e.horizon)..tr(" 秒"," s"),BLUE,w)
      label(parent,tr("每格工时 ","Work per tile ")..number(e.site.seconds_per_tile)
        ..tr(" 秒    实体占地 "," s    Occupied ")..e.site.occupied_tiles
        ..tr(" 格    最大临边空地 "," tiles    Largest open edge rectangle ")..e.site.edge_tiles..tr(" 格"," tiles"),DIM,w)
      label(parent,tr("固体在途占用 ","In-transit solids ")..number(e.inventory_seconds)
        ..tr(" 秒    预计回收 "," s    Recoverable ")..number(e.inventory_recovered_seconds)..tr(" 秒"," s"),DIM,w)
      if b.work_per_effective_second then
        label(parent,tr("每有效生产秒的投入 ","Work per effective second ")..number(b.work_per_effective_second),DIM,w)
      end
      if b.economic_scope=="known_work_only" or not e.inventory_complete then
        label(parent,tr("有缺价项，仅统计已知工时。","Some prices are missing. Only known work is shown."),GOLD,w)
      end
      if not measured and not e.forecast.complete then label(parent,tr("仅覆盖可估计的交付路径。","Only modelled delivery paths are included."),GOLD,w) end
    end
    if b and b.cost_loss then
      label(parent,tr("与本次可行方案的单项最低值相比，面积多 ","Compared to the best individual values, area is up ")..number(b.area_loss*100)..tr("%，布局用料工时多 ","% and material time is up ")..number(b.cost_loss*100)..tr("%。","%."),DIM,w)
    elseif b and b.known_work_loss then
      label(parent,tr("缺价清单相同的方案中，已知制造工时比最低值多 ","Known manufacturing work above the minimum with the same unpriced bill    ")..number(b.known_work_loss*100).."%",DIM,w)
    elseif b then
      label(parent,cost.captured and tr("该方案缺少有效工时基准。","No work benchmark for this layout.") or tr("快照缺少建造配方，请从游戏重新导出。","Construction recipes missing. Export a new snapshot in the game."),GOLD,w)
    end
    if b and b.shape_loss and m.shape and m.shape.target>0 then
      label(parent,tr("外形超出首选区间的扣分为 ","Shape penalty outside the preferred range is ")..number(b.shape_loss*100)..tr("%，与面积和可比的用料工时一起评分。","%. The score also considers area and comparable construction times."),DIM,w)
    end
    label(parent,tr("额定负载 ","Rated load ")..number(p.watts/1e6)..tr(" MW    机器 "," MW    Machines ")..number(p.machines/1e6)..tr(" MW    插件塔 "," MW    Beacons ")..number(p.beacons/1e6)..tr(" MW    物流与控制 "," MW    Logistics and control ")..number(p.logistics/1e6).." MW",BLUE,w)
    if p.unrated>0 then label(parent,tr("缺少 ","Missing power ratings for ")..W.count(p.unrated," 个控制器","controller")..tr("的功率。","."),GOLD,w) end
    if cost.captured then
      if cost.processing_us and cost.processing_us>0 then
        label(parent,tr("全厂已估工时    采集 ","Estimated factory work    Extraction ")..number(cost.extraction_us/1e6)
          ..tr(" 秒    加工及回收 "," s    Processing and recycling ")..number(cost.processing_us/1e6)..tr(" 秒"," s"),DIM,w)
      end
      label(parent,tr("工时按各星球可用工序的采集、加工和回收时间计算，不计星际运输。布局用料包括插件塔、塔内插件、进出料和电网。","Work covers extraction, crafting and recycling across planets, excluding interplanetary transport. Layout materials include beacons, beacon modules, transport and power. ")
        ..(m.beacons and m.beacons.joint and tr("联合优化还计入机器和机内插件。","Joint optimization also counts machines and their modules.") or tr("机器及机内插件仅计入全厂清单。","Machines and their modules count only toward the factory total.")),DIM,w)
    end
    if #cost.unpriced>0 then
      label(parent,tr("未估价    ","Unpriced    ")..#cost.unpriced..tr(" 种"," types"),GOLD,w)
      for _,v in ipairs(cost.unpriced) do
        label(parent,{"",title(v.reason=="no_placement" and "entity" or "item",v.name),
          v.quality=="normal" and "" or " · "..v.quality," × ",v.count,"    ",reasons[v.reason]},DIM,w)
      end
    end
  end
  local function inlet_plans(parent,plans,w)
    if not plans or #plans==0 then return end
    label(parent,tr("集中进料试排 · 入口数 × 每口流量（最低带速）","Grouped inlet trials · Count × rate per inlet (minimum belt speed)"),GOLD,w)
    for i,plan in ipairs(plans) do
      local reasons={}
      for name,n in pairs(plan.failures) do reasons[#reasons+1]=name.." × "..n end
      table.sort(reasons)
      local text=tr("方案 %d · 静态通过 / 试排 %d / %d","Plan %d · Static passes / trials %d / %d"):format(i,plan.passed,plan.attempts)
      label(parent,text..(#reasons>0 and " · "..table.concat(reasons," · ") or ""),DIM,w)
      local line={""}
      for _,v in ipairs(plan.inputs) do
        line[#line+1]={"",title("item",v.material)," ",v.count," × ",number(v.per_port),"/s (",title("entity",v.minimum_belt),")    "}
        if #line==5 then label(parent,line,BLUE,w) line={""} end
      end
      if #line>1 then label(parent,line,BLUE,w) end
    end
  end
  local function report(parent,c,w)
    local r=c.result
    local m,a=r.summary,r.assessment
    local entry=a.attempts[#a.attempts]
    local compiled=c.last_compile and c.last_compile.settings
    if compiled and (compiled.signals~=c.form.settings.signals or compiled.regulation~=c.form.settings.regulation) then
      label(parent,tr("信号或限产设置已改变。此处仍是上次编译的蓝图，重新编译后新设置才会生效。",
        "Circuit or output limit settings changed. This blueprint uses the previous settings. Recompile to apply the changes."),GOLD,w)
    end
    if r.rechecking then
      label(parent,tr("本次复核未完成。以下为上次验收记录，复核通过后可取图。","Verification did not finish. The last acceptance is shown below. Verify again before taking the blueprint."),RED,w)
    end
    local heading=label(parent,tr("综合推荐    ","Recommended    ")..body_size(m),GOLD,w)
    heading.style.font="heading-1"
    heading.tooltip=F.area_note
    label(parent,tr("编译版本    ","Compiler version    ")..m.compiler.version,DIM,w).tooltip=m.compiler.build.."\n"..m.compiler.commit
    if r.history_error then
      label(parent,tr("蓝图可以正常领取，但未能保存历史。请检查后端历史目录和写入权限。",
        "The blueprint is available but could not be saved to history. Check the backend history folder and write permissions."),GOLD,w)
    elseif r.history_id then
      label(parent,tr("已保存到后端的「蓝图历史」，可在那里对照生产图和实体布局。",
        "Saved to the backend's blueprint history. Open it to compare the production graph and layout."),DIM,w)
    end
    label(parent,full_size(m)..tr("    机器 ","    Machines ")..m.machines..tr("    实体 ","    Entities ")..m.entities,DIM,w)
    label(parent,tr("主体排除物品入口专用的两个地下带端点和常量运算器，保留电杆等设施。拼接按完整布局计算。","The main area excludes two underground belt ends and one constant combinator per item inlet. Poles count. Tiling uses full dimensions."),DIM,w)
    quote(parent,m,w)
    if m.topology then
      local r=m.topology
      label(parent,tr("物料带路径 %d 格 · 转弯 %d 处 · 地下带 %d 对","Belt travel %d tiles · %d turns · %d underground pairs"):format(r.steps,r.turns,r.underground_pairs),BLUE,w)
      label(parent,tr("厂内独立带路 %d 条 · 分支主干 %d 条 · 取料口 %d 处","Internal belt circuits %d · Trunks %d · Takeoffs %d"):format(r.internal_belts,r.trunks,r.takeoffs),DIM,w)
    end
    if m.beacons then
      local b=m.beacons
      if m.topology then
        label(parent,tr("仅覆盖一台机器的插件塔 %d 座","Beacons serving one machine %d"):format(m.topology.single_beacons),DIM,w)
      end
      label(parent,tr("插件塔 ","Beacons ")..b.count..tr(" 座    塔内插件 ","     Beacon modules ")..b.modules..tr(" 个    占地 ","     Area ")..b.tiles..tr(" 格    耗电 "," tiles    Power ")..number(b.watts/1000000).." MW",BLUE,w)
      label(parent,tr("已核对 ","Verified ")..b.machines..tr(" 台受影响机器，共 "," affected machines and ")..b.connections..tr(" 次覆盖。每座平均服务 "," beacon effects. Machines per beacon: mean ")..number(b.average)..tr(" 台，最多 ",", max ")..b.maximum..tr(" 台。","."),DIM,w)
      for _,line in ipairs(b.lines) do
        local counts={}
        for _,v in ipairs(line.coverage) do counts[#counts+1]=v.hits..tr(" 塔 × "," beacons × ")..v.machines..tr(" 台"," machines") end
        label(parent,{"",title("recipe",line.recipe),tr("    规划 ","    Planned "),line.planned_machines,tr(" 台 × "," machines × "),line.reference,tr(" 塔    实际 "," beacons    Actual "),table.concat(counts,tr("、",", ")),tr("    计划 ","    Plan "),number(60*line.planned),
          tr(" / 产能 "," / capacity "),number(60*line.capacity),tr(" 批/分"," crafts/min")},BLUE,w)
      end
    end
    if m.shape then
      local target=m.shape.target
      local note=tr("自动紧凑","Auto compact")
      if target and target>0 then
        note=tr("目标 ","Target ")..number(target).." ∶ 1    "..(m.shape.band==0 and tr("位于首选比例区间","Within preferred ratio") or tr("超出首选比例区间","Outside preferred ratio"))
      end
      label(parent,tr("主体宽高比 ","Main aspect ratio ")..number(m.body_span[1]/m.body_span[2]).." ∶ 1    "..note,DIM,w).tooltip=
        tr("外形偏好综合考虑主体和生产物流范围。后者还会排除电杆与控制设施。","Shape preference considers both the main area and the production and transport area. The latter also excludes poles and controls.")
    end
    if m.power then
      label(parent,tr("供电设施 ","Power poles ")..m.power.poles..tr(" 座    物流分支 ","     Transport branches ")..m.branches..tr(" 条",""),DIM,w)
    end
    if m.power and m.power.installed then
      for k,count in pairs(m.power.installed) do label(parent,{"",title("entity",k)," × ",count},BLUE,w) end
    end
    if m.profile then
      local p=m.profile
      if p.diagnostics then
        local d=p.diagnostics
        local hit=p.route_lookups>0 and (number(100*p.route_hits/p.route_lookups).."%") or "—"
        label(parent,tr("各线程累计用时    排布 %s ms    寻路 %s ms    复核 %s ms","Combined worker time    Placement %s ms    Routing %s ms    Review %s ms"):format(number(p.placement_us/1000),number(p.detail_us/1000),number(p.review_us/1000)),DIM,w)
        label(parent,tr("管道 %s ms    寻路引导 %s ms    设备选型 %s ms    供电 %s ms","Pipes %s ms    Guidance %s ms    Equipment %s ms    Power %s ms"):format(number(p.pipes_us/1000),number(p.guide_us/1000),number(p.equipment_us/1000),number(p.power_us/1000)),DIM,w)
        label(parent,tr("寻路 %s 次 · 展开状态 %s 个 · 首轮路径缓存命中率 %s (%s/%s)","Searches %s · States expanded %s · Initial route cache hit rate %s (%s/%s)"):format(number(p.routes),number(p.route_expansions),hit,number(p.route_hits),number(p.route_lookups)),DIM,w)
        label(parent,tr("延长布线 %d 次 · 观察到停滞 %d 次 · 跳过等价箱型 %d 种","Extended routing %d · Stalls observed %d · Equivalent chest choices skipped %d"):format(d.extended,d.stalled,p.equivalent_buffers_skipped),DIM,w)
        if d.routing_fixed_conflicts>0 or d.routing_round_limited>0 then
          label(parent,tr("固定位置冲突 %d 次 · 布线轮数用完 %d 次","Fixed resource conflicts %d · Routing round limit reached %d"):format(d.routing_fixed_conflicts,d.routing_round_limited),DIM,w)
        end
        if d.routing_work_limited and d.routing_work_limited>0 then
          label(parent,tr("达到单次寻路工作量上限的试排 %d 次","Trials that reached the routing work limit %d"):format(d.routing_work_limited),DIM,w)
        end
        if d.bus_attempts>0 then
          label(parent,tr("多处分流试排 %d 次，其中因拥堵退出 %d 次","Multi-takeoff trials %d · Blocked by congestion %d"):format(d.bus_attempts,d.bus_congested),DIM,w)
        end
        local reasons={}
        for _,v in ipairs(d.rejections) do reasons[#reasons+1]=v.reason.." × "..v.count end
        if #reasons>0 then label(parent,tr("各阶段淘汰原因 · ","Eliminations by stage · ")..table.concat(reasons," · "),DIM,w) end
        inlet_plans(parent,d.inlet_plans,w)
      end
      label(parent,tr("联合优化    ","Joint optimization    ")..W.count(p.partitions," 种分组","grouping").."    "..W.count(p.structures," 种结构","structure").."    "..W.count(p.valid," 个可行方案","feasible layout").."    "..number(p.total_ms).." ms",DIM,w)
      if p.branches and p.branches.partial_delivery then
        label(parent,tr("已通过静态复核。搜索分支未凑足目标样本，布局比较范围有限。","Static verification passed. No branch reached its sample target, so fewer layouts were compared."),DIM,w)
      end
      if p.allocation then
        label(parent,(tr("预算 %d 次 · %d 线程 · 每组上限 %d 台 · 种子 %d","Budget %d · Threads %d · Group limit %d · Seed %d")):format(p.allocation.budget,p.config.workers,p.limit,p.config.seed),DIM,w)
        for _,row in ipairs(p.allocation.rounds or {}) do
          local names={manual=tr("手动","Manual"),start=tr("起步","Start"),resume=tr("补样本","Resume"),repair=tr("修复","Repair"),
            refine=tr("细化","Refine"),explore=tr("探索","Explore"),balance=tr("均衡","Balance")}
          local active={}
          for i,amount in ipairs(row.limits) do active[i]=names[row.modes[i]].." "..number(amount) end
          label(parent,(tr("第 %d 轮  %s  试排 %d 次，通过 %d 次，新增 %d 个布局  %s ms","Round %d  %s  %d tried, %d passed, %d new layouts  %s ms")):format(row.round,table.concat(active," / "),row.attempts,row.verified,row.new_layouts,number(row.elapsed_ms)),DIM,w)
          label(parent,row.reason..(row.stop and tr("。",". ")..row.stop or ""),DIM,w)
        end
      end
    end
    if m.exchange then
      local e=m.exchange
      label(parent,tr("联合改线试探 ","Joint reroutes tried ")..e.probes..tr(" 次    接受 ","     Accepted ")..e.accepted..tr(" 次",""),DIM,w)
    end
    if m.fluid_networks then
      local joins=0
      for _,net in ipairs(m.fluid_networks) do joins=joins+net.direct end
      label(parent,tr("独立流体网络 ","")..W.count(#m.fluid_networks," 个","independent fluid network")..tr("，设备直连 "," and ")..W.count(joins," 处","direct connection")..tr("。已逐网核对流量。",". Flow verified in each network."),BLUE,w)
    end
    local stackTitle=false
    for key,v in pairs(m.stacks or {}) do
      local layers=(m.belt_stacks or {})[key]
      if v.multiplier or v.base~=v.measured or layers then
        if not stackTitle then label(parent,tr("物品堆叠","Item stacks"),GOLD,w) stackTitle=true end
        label(parent,{"",title("item",key),"    ",v.multiplier and v.base.." × "..v.multiplier or tr("自动","Auto"),
          tr("    每格 ","    Per slot "),v.planned,tr("    实测上限 ","    Game limit "),v.measured,
          tr("    带上层数 ","    Belt layers "),layers or 1},BLUE,w)
      end
    end
    if m.material_qualities then
      label(parent,tr("物料品质","Material quality"),GOLD,w)
      for key,q in pairs(m.material_qualities) do label(parent,{"",title("item",key)," · ",title("quality",q)},BLUE,w) end
    end
    if m.sorting then
      local s=m.sorting
      label(parent,tr("混带分拣","Mixed belt sorting"),GOLD,w)
      label(parent,tr("机器 %d  ·  混合带 %d  ·  合流 %d  ·  筛选分流器 %d","Machines %d  ·  Mixed belts %d  ·  Merges %d  ·  Filtered splitters %d"):format(s.machines,s.trunks,s.merges,s.filters),BLUE,w)
      if s.by_quality then
        for _,p in ipairs(m.ports) do
          if p.role=="output" and p.quality then
            label(parent,{"",title("item",p.item)," · ",title("quality",p.quality),
              tr("  第 %d 行第 %d 列  %.5g /s","  Row %d, column %d  %.5g /s"):format(p.row,p.column,p.required_rate)},BLUE,w)
          end
        end
      end
      local b=m.simulation and m.simulation.sorting
      if b and m.simulation.trials>0 then
        label(parent,tr("堵塞 %d  ·  恢复 %d  ·  未恢复 %d  ·  最长 %.2f 秒","Blockages %d  ·  Recovered %d  ·  Pending %d  ·  Longest %.2f s"):format(b.blocked,b.recovered,b.pending,b.longest_seconds),DIM,w)
      end
    end
    if m.quality_rates then
      label(parent,tr("升品产物","Quality outputs"),GOLD,w)
      label(parent,m.sorting and m.sorting.by_quality and tr("目标按各品质合计，各档分带交付。以下为每秒期望产量。","Each quality has separate output belts. Rates per second count toward one combined target.") or
        tr("目标按各品质合计。各档在同一出口混合交付，以下为每秒期望产量。","The target counts all qualities together. Each outlet mixes grades. The figures below are expected rates per second."),DIM,w)
      for key,rates in pairs(m.quality_rates) do
        local line={"",title("item",key)}
        local q=prototypes.quality.normal
        while q do
          if rates[q.name] then
            line[#line+1]="    "
            line[#line+1]=title("quality",q.name)
            line[#line+1]=(" %.5g"):format(rates[q.name])
          end
          q=q.next
        end
        label(parent,line,BLUE,w)
      end
    end
    if m.heat then
      local h=m.heat
      label(parent,tr("外部供热","External heat"),GOLD,w)
      label(parent,(tr("工艺 %.4g MW，实装防冻 %.4g MW（FP %.4g MW），共 %d 根热管。",
        "Process %.4g MW, installed heating %.4g MW (FP %.4g MW), %d heat pipes.")):format(h.process_watts/1e6,h.heating_watts/1e6,h.planned_heating_watts/1e6,h.pipes),BLUE,w)
      for _,q in ipairs(h.inlets) do
        label(parent,directions[q.edge]..(tr("侧第 %d 行第 %d 列，%.4g MW，入口温度需高于 %.2f °C。",
          " edge, row %d, column %d. Supply %.4g MW above %.2f °C.")):format(q.row,q.column,q.watts/1e6,q.minimum_temperature),BLUE,w)
      end
      if h.converged==false then
        label(parent,tr("热网功率平衡未收敛，入口数据未经确认。","Heat balance did not converge. Inlet estimates are unverified."),GOLD,w)
      end
      label(parent,tr("按稳态估算入口功率和温度。同一热网各口等温供热，冷启动需预热并保留温差余量。","Steady-state estimates assume equal inlet temperatures on each network. Preheat the pipes and allow temperature headroom."),DIM,w)
    end
    if m.freshness then
      label(parent,tr("保质期与等待","Shelf life and waiting"),GOLD,w)
      for k,t in pairs(m.freshness) do
        label(parent,{"",title("item",k),t.conditional and tr(" · 未填入口按满鲜估算"," · Unspecified inlets assumed fresh") or "",
          (tr("  起点 %.2f%%，抵达 %.2f%%，剩余 %.2f 秒","  Start %.2f%%, arrival %.2f%%, %.2f s left")):format(100*t.start,100*t.arrival,t.remaining_seconds)},BLUE,w)
        label(parent,(tr("运输 %.2f 秒，批量等待 %.2f 秒，满带约 %.2f 秒。","Travel %.2f s, batch wait %.2f s, full belt about %.2f s.")):format(t.travel_seconds,t.waiting_seconds,t.full_belt_seconds),DIM,w)
        local h=t.hatch
        if h then
          label(parent,{"",tr("过期会孵化敌对单位 ","Expiry spawns hostile "),title("entity",h.entity),
            (tr("。同堆每 %d 件触发一次，不足一组也会触发。起点新鲜度需高于 %.2f%%。停机前切断供料、排空库存并做好防御。",
            ". Each group of up to %d expiring together in a stack triggers a spawn. Starting freshness must exceed %.2f%%. Stop supply, drain stock and secure the area before shutdown.")):format(h.items_per_trigger,100*h.minimum_start)},RED,w)
          for _,v in ipairs(h.intakes or {}) do
            label(parent,(tr("设备 %d 的待用库存低于 %d 时补料。","Machine %d requests a refill below %d unused items.")):format(v.machine,v.below),DIM,w)
          end
        end
        for _,c in ipairs(t.controls or {}) do
          label(parent,(tr("设备 %d 读取整条传送带，库存低于 %d 时开机。","Machine %d reads the entire belt and runs below %d items.")):format(c.machine,c.below),DIM,w)
        end
        local q=t.research
        if q then
          label(parent,(tr("折合满鲜 %.5g 个/秒，供料需 %.5g 个/秒，最低入口新鲜度 %.2f%%。","%.5g/s fresh equivalent requires %.5g/s input. Minimum inlet freshness %.2f%%.")):format(q.equivalent_rate,q.required_rate,q.minimum_entry*100),GOLD,w)
          for _,v in ipairs(q.curve) do
            label(parent,(tr("入口 %g%%  %s","Inlet %g%%  %s")):format(v.entry*100,v.required_rate and (number(v.required_rate)..tr(" 个/秒"," /s")) or tr("抵达前过期","Expires before arrival")),v.feasible and DIM or RED,w)
          end
        end
      end
      for _,q in ipairs(m.cleanup or {}) do
        label(parent,{"",tr("保持清理口畅通  ","Keep spoilage outlet clear  "),title("item",q.item),"  ",directions[q.edge],tr("侧 第 "," edge · row "),q.row,tr(" 行，第 ",", column "),q.column,tr(" 列","")},GOLD,w)
      end
    end
    if m.variability then
      local v=m.variability
      label(parent,tr("随机产出与库存 · ","Random output and inventory · ")..v.seconds..tr(" 秒"," s"),GOLD,w)
      label(parent,tr("平均供需相等时，有限缓存仍有断料和积压风险。极端产量用于比较，冷启动没有预填库存。","Even at equal average rates, finite buffers can run empty or fill up. Extremes are for comparison. Cold starts have no prefilled inventory."),DIM,w)
      for k,t in pairs(v.materials) do
        label(parent,{"",title("item",k),tr("  产量标准差 ","  Output standard deviation "),number(t.deviation),tr("，可用库存上限 ",", usable capacity "),number(t.buffer)},BLUE,w)
        if t.empty_from_full_seconds and t.full_from_empty_seconds then
          label(parent,(tr("持续最低产量下从满到空 %.2f 秒，持续最高产量下从空到满 %.2f 秒。","Full to empty at minimum output %.2f s, empty to full at maximum output %.2f s.")):format(
            t.empty_from_full_seconds,t.full_from_empty_seconds),DIM,w)
        end
      end
      for _,t in ipairs(v.covariance) do
        label(parent,{"",title("item",t.a),tr(" 与 "," and "),title("item",t.b),tr(" 单次常规完工的协方差为 "," have covariance per normal craft of "),number(t.normal)},DIM,w)
      end
    end
    if m.delivery_timing then
      local t=m.delivery_timing
      label(parent,tr("多级物流估算","Production and transport estimates"),GOLD,w)
      if t.truncated then
        label(parent,tr("达到事件上限，未使用部分结果选型。","Event limit reached. Partial results were excluded from ranking."),DIM,w)
      else
        if t.nominal_only then
          label(parent,tr("从空线启动。第 %d 秒起观察 %d 秒满供交付，未评估缺料与恢复。实际产量以游戏为准。",
            "From empty, after %d s of warm-up, observed full supply for %d s. Shortage and recovery were not tested. Actual output may vary.")
            :format(t.warmup_seconds,t.window_seconds),DIM,w)
        else
          label(parent,tr("从空线启动。第 %d 秒起观察 %d 秒，分别按满供和 %.1f%% 供料估算，实际产量以游戏为准。",
          "From empty, after %d s of warm-up, observed for %d s with full and %.1f%% supply. Actual output may vary.")
          :format(t.warmup_seconds,t.window_seconds,100*t.supply_fraction),DIM,w)
        end
        local pair=t.nominal.adjacent
        if pair then
          local state={
            balanced=tr("两段均达标，库存收支平衡。","Both windows met their targets with balanced inventory."),
            window_shift=tr("交付跨窗，合计达标，库存收支平衡。","Deliveries crossed the window boundary. Combined targets were met with balanced inventory."),
            below_both=tr("同一产物连续两段未达标。","The same product missed its target in both windows."),
            unsettled=tr("尚不能确认供需稳定。","Steady flow is still uncertain.")
          }
          label(parent,tr("满供最低交付率 %.2f%%，连同前一段共 %d 秒为 %.2f%%。",
            "Lowest full-supply delivery %.2f%%. Including the preceding window, over %d s it was %.2f%%.")
            :format(100*t.nominal.minimum_fulfillment,pair.duration_seconds,100*pair.minimum_fulfillment).." "..state[pair.status],DIM,w)
          if pair.status=="below_both" and pair.split_wait_material then
            label(parent,{"",title("item",pair.split_wait_material),tr(
              "　两段都出现同一库存的一个出口多取、另一个少取。少取的一侧也有机器等料。",
              "  In both windows, one outlet drew more than planned and another drew less from the same inventory. A machine on the latter route also waited for this item.")},GOLD,w)
          end
        end
        for key,v in pairs(t.nominal.deliveries) do
          local partial=t.limited and t.limited.deliveries[key]
          label(parent,{"",title("item",key),tr("  首件 ","  First output "),v.first_seconds and number(v.first_seconds)..tr(" 秒"," s") or "—",
            tr(" · 满供 "," · Full "),number(v.delivered_per_second),partial and tr("/秒 · 缺料 ","/s · Limited ") or "",partial and number(partial.delivered_per_second) or "",
            tr("/秒 · 成品库存变化 ","/s · Finished stock change "),number(v.unshipped_change)},BLUE,w)
          if v.hand_change and v.window_deficit>0 then
            label(parent,tr("本段交付 %s 件，机械臂持有量变化 %s，带上 %s，机内 %s，箱内 %s。",
              "Delivered %s this window. Stock changes in hands %s, on belts %s, in machines %s, in chests %s.")
              :format(number(v.window_delivered),number(v.hand_change),number(v.belt_change),
                      number(v.machine_change),number(v.store_change)),DIM,w)
          end
        end
        if t.recovery then label(parent,t.recovered_by_seconds and tr("恢复满供后 %d 秒内，所有出口至少有一个共同窗口达到目标。",
          "Within %d s of restoring supply all outlets met their targets in the same window."):format(t.recovered_by_seconds)
          or tr("恢复供料后的观察期内，未见所有出口同时达标。","No window met all targets after supply was restored."),DIM,w) end
      end
    end
    if m.simulation then
      local t=m.simulation
      label(parent,(tr("离散事件模拟 · %d 秒 · 种子 %d","Discrete event simulation · %d s · seed %d")):format(t.seconds,t.seed),GOLD,w)
      label(parent,(t.requires_charge and tr("仅投入声明的启动量。","Only the declared initial charge was added. ") or tr("从空线启动。","Started empty. "))..
        tr("按物料汇总库存和在途量，假定清理口畅通。样本不能替代实机验收。","Inventory and items in transit are pooled by material. Spoilage outlets are assumed clear. Samples cannot replace in-game acceptance."),DIM,w)
      if t.truncated then label(parent,tr("达到事件上限，已排除未跑完的样本。计划 ","Event limit reached. Incomplete samples excluded. Planned ")..t.requested..tr(" 次，完成 ",", completed ")..t.trials..tr(" 次。","."),RED,w) end
      local phase=t.phases and t.phases[1]
      local checkpoint=phase and phase.startup_observation
      if checkpoint then
        label(parent,tr("启动观察 · %.1f 秒内有 %d / %d 台机器完成首批。","Startup observation · By %.1f s, %d of %d machines finished their first batch."):format(checkpoint.seconds,checkpoint.machines_finished,t.machines),DIM,w)
      end
      if t.effective_loss_seconds then
        label(parent,tr("按交付缺口折算 · 启动损失 %.1f 秒，稳态损失 %.1f 秒。","Equivalent delivery loss · %.1f s during startup, %.1f s during steady operation."):format(t.startup_loss_seconds,t.steady_loss_seconds),DIM,w)
      end
      if t.first_batch_seconds then label(parent,tr("自动积累首批原料平均用时 ","Mean time to accumulate the first charge: ")..number(t.first_batch_seconds)..tr(" 秒。"," s."),DIM,w) end
      label(parent,(tr("%d / %d 次进入持续观察，启动时限 %.1f 秒。","Steady samples %d / %d    Startup time limit %.1f s.")):format(t.steady,t.trials,t.cold_limit),BLUE,w)
      if t.steady>0 then
        label(parent,(tr("平均准备 %.1f 秒。断料 %d 次，堵料 %d 次，过期 %d 次。有恢复 %d 次，结束时仍等待 %d 次。均按样本计。","Mean preparation %.1f s. Samples with starvation %d, blockage %d, spoilage %d, recovery %d, still waiting at end %d."))
          :format(t.ramp_seconds,t.shortage,t.blocked,t.spoiled,t.recovered,t.pending),DIM,w)
        for k,v in pairs(t.materials) do
          label(parent,{"",title("item",k),tr("  最长等待 ","  Longest wait "),number(v.longest_seconds),tr(" 秒，峰值库存 "," s, peak stock "),number(v.peak),
            v.delivered_per_second and tr("，模拟交付 ",", simulated delivery ")..number(v.delivered_per_second)..tr("/秒","/s") or ""},BLUE,w)
        end
      end
      if t.restart then
        local q=t.restart
        if q.hatch_risk then label(parent,tr("停机试验出现孵化风险，无法确认安全恢复。","The pause exposed a hatching risk. Safe recovery is unverified."),RED,w) end
        label(parent,(tr("另测暂停取料 %.1f 秒。","Additional pickup pause of %.1f s. ")):format(q.pause_seconds)..(q.truncated and tr("未完成恢复观察。","Recovery observation incomplete.") or
          tr("过期约 ","About ")..number(q.expired)..tr(" 件，恢复需求后"," items expired. When demand resumed, ")..(q.restarted and tr("已重新取料。","pickup restarted.") or tr("未观察到全部恢复。","full recovery was not observed."))),DIM,w)
      end
      local u=m.runtime_selection
      if u then
        local reasons={selected=tr("已选用","Selected"),incomplete_observation=tr("观察未完成","Incomplete observation"),
          incomplete_reference=tr("基准观察未完成","Incomplete reference"),risk_regression=tr("运行风险增加","Higher operating risk"),
          different_evidence=tr("观察条件不同","Different conditions"),economic_tradeoff=tr("综合代价更高","Higher combined cost"),
          no_dynamic_gain=tr("未改善交付","No delivery gain"),safer_alternative=tr("另有更稳定的方案","Safer alternative"),
          lower_combined_loss=tr("另有综合损失更低的方案","Lower combined loss elsewhere")}
        for _,q in ipairs(u.compared) do
          if q.pools and q.pools>0 then
            local reason=reasons[q.reason] or ""
            local probe=q.startup_observation
            local start=q.ramp_seconds and tr("准备 %.1f 秒 · ","Ready in %.1f s · "):format(q.ramp_seconds)
              or probe and tr("启动观察 %.1f 秒 · %d 台已完工 · ","Startup observation %.1f s · Machines with a completed batch %d · "):format(probe.seconds,probe.machines_finished) or ""
            local loss=q.steady_loss_seconds and tr("稳态损失 %.1f 秒 · ","Steady loss %.1f s · "):format(q.steady_loss_seconds) or ""
            if q.worse and #q.worse==1 and q.worse[1]=="steady_loss_seconds" then reason=tr("稳态交付缺口更大","Larger steady delivery deficit") end
            label(parent,tr("候选 %d · %d 个回流库存区 · %d 格 · ","Candidate %d · %d return pools · %d tiles · "):format(q.id,q.pools,q.body_area)..
              start..loss..reason,DIM,w)
          end
        end
      end
      if u then label(parent,tr("复核 ","Checked ")..#u.compared..tr(" 个候选。",#u.compared==1 and " candidate. " or " candidates. ")..(u.changed and tr("按启动和库存表现调整了推荐。","Recommendation adjusted for startup and inventory.") or tr("保留面积和工时综合推荐。","Kept the area and construction time recommendation.")),DIM,w) end
    end
    if m.adjustable_arms and m.adjustable_arms>0 then
      label(parent,(tr("可调机械臂 %d 只    转角 ≤90° 的有 %d 只，其中 ≤45° 的有 %d 只","%d adjustable inserters    %d rotate ≤90°, including %d at ≤45°")):format(
        m.adjustable_arms,m.arms_le_90,m.arms_le_45),BLUE,w).tooltip=tr("按蓝图实际取放点计算夹角，包含传送带侧偏移。","Angles use actual blueprint pickup and drop points, including belt lane offsets.")
    end
    if m.direct_transfers then
      local d=m.direct_transfers
      label(parent,tr("机器直插 ","Direct inserters ")..d.count..tr(" 只，转角 ≤90° 的有 ",", of which ≤90°: ")..d.le_90..tr(" 只，计划合计 ",", planned total ")..number(d.rate)..tr(" 件/s"," items/s"),BLUE,w)
    end
    if m.startup and #m.startup>0 then
      label(parent,tr("启动前准备","Before startup"),GOLD)
      local group,list={},{}
      for _,v in ipairs(m.startup) do
        if v.kind=="fluid" then
          label(parent,{"",title("fluid",v.material),tr("    顶边左起第 ","    Top edge, from left: tile "),v.column,tr(" 格，",", "),number(v.temperature),tr(" °C。罐内达到 "," °C. Stop the pump at "),v.threshold,tr(" 后停泵，含 "," in the tank, including "),number(v.margin),tr(" 余量。实际投料还包括管网与机器存量。停泵后请断开外源。"," reserve. Actual input also fills pipes and machines. Disconnect the external source after the pump stops.")},BLUE,w)
        else
          local k=v.material.."/"..v.count
          if not group[k] then
            group[k]={item=v.material,count=v.count,mode=v.mode,n=0,column=v.column,row=v.row,blocked_sources=v.blocked_sources}
            list[#list+1]=group[k]
          end
          group[k].n=group[k].n+1
        end
      end
      local net=m.startup_network
      local function location(v) return tr("第 ","Column ")..v.column..tr(" 列、第 ",", row ")..v.row..tr(" 行","") end
      if net then
        label(parent,tr("蓝图自带 ","The blueprint includes ")..W.count(#net.roboports," 座机器人指令平台","roboport")..tr("。按左上角起算，在",". Measured from the top left, at ")..location(net)..tr("的被动供货箱放入下列启动料，在"," place the startup items in the passive provider chest. At ")..location(net.robot_entry)..tr("的平台放入 "," place in the roboport: ")..W.count(net.robots," 架物流机器人","logistic robot")..tr("。","."),BLUE,w)
        label(parent,tr("无需厂外物流覆盖。如需保持独立，请让本厂物流区与其他物流网分开。","No external logistics coverage is needed. Keep this network separate from neighboring networks to preserve isolation."),DIM,w)
      end
      for _,v in ipairs(list) do
        local total=v.n*v.count
        local action
        if v.mode=="request" then
          action=tr("集中供货箱共放 ","Place a total of ")..total..tr(" 件，自动配送到 "," items in the provider chest for automatic delivery to ")..v.n..tr(" 个申请箱。"," requester chests.")
        elseif v.n==1 then
          action=tr("左上角起算，","From the top left, ")..location(v)..tr("的启动箱放 ",": add to the startup chest ")..total..tr(" 件。"," items.")
        else
          action=v.n..tr(" 个启动箱，每箱 "," startup chests × ")..v.count..tr(" 件，共 "," items, total ")..total..tr(" 件。按标识手动放入一次。"," items. Add once as marked.")
        end
        label(parent,{"",title("item",v.item),"    ",action},BLUE,w)
        F.startup_reason(parent,v.blocked_sources,w)
      end
    end
    local mode=a.mode=="static" and tr("静态复核","Static check") or a.mode=="cold" and tr("FB 冷启动","FB cold start") or tr("FB 热启动","FB warm start")
    label(parent,mode..(a.passed and tr("通过"," passed") or tr("未通过"," failed")).."    ·    "..W.count(#a.attempts," 次验收","check")..tr("    ·    任务耗时 ","    ·    Elapsed ")..number(r.elapsed_ms).." ms",
      a.passed and GREEN or RED,w).tooltip=m.sig
    if entry.static then
      local check=entry.static
      label(parent,(check.checker or "")..(check.ratio and tr("    达成率 ","    Target met ")..number(check.ratio*100).."%" or ""),DIM,w)
      for _,k in ipairs(check.expected_products or {}) do
        label(parent,{"",title(prototypes.fluid[k] and "fluid" or "item",k),tr(" 产量有波动，静态复核按长期平均值计算。"," has variable output. Static verification uses long-term averages.")},GOLD,w)
      end
    end
    if a.mode=="static" then
      label(parent,tr("静态复核核对稳态供需和实际供货路径。启动、堵塞与库存波动仍需实测。","Static checks cover steady supply, demand and routes. Test startup, congestion and inventory fluctuations in the game."),DIM,w)
    else
      for i,step in ipairs(a.attempts) do
        local passed=step[a.mode] and step[a.mode].passed and (not step.control or step.control.passed)
        label(parent,tr("第 ","Layout ")..i..tr(" 个方案    主体 ","    Main ")..step.body_area..tr(" 格    完整布局 "," tiles    Full ")..step.area..tr(" 格    "," tiles    ")..(passed and tr("通过","Passed") or tr("未通过","Failed")),passed and GREEN or RED,w)
        for _,v in ipairs(step[a.mode] and step[a.mode].errors or {}) do label(parent,v,RED,w) end
        for _,v in ipairs(step.control and step.control.errors or {}) do label(parent,v,RED,w) end
      end
    end
    for k,q in pairs(m.emissions_per_minute or {}) do
      label(parent,(k=="custom-spores" and tr("FP 孢子排放 ","FP spores ") or tr("FP 污染排放 ","FP pollution "))..number(q)..tr(" /分钟"," /min"),DIM,w)
    end
    label(parent,tr("对外输出","Outputs"),GOLD)
    for k,v in pairs(m.services or {}) do
      label(parent,{"",title("entity",k),tr("    计划 ","    Plan "),W.service_rate(k,v.planned),tr("    实装额定 ","    Installed rating "),W.service_rate(k,v.installed)},GREEN,w)
      if k=="custom-electric-power" then
        label(parent,{"",tr("FP 总发电 ","FP generation "),W.service_rate(k,v.gross),tr("    自用 ","    On-site load "),W.service_rate(k,v.internal),
          tr("    外购 ","    Grid import "),W.service_rate(k,v.import),tr("    净外送 ","    Net export "),W.service_rate(k,v.planned)},BLUE,w)
        label(parent,{"",tr("按额定负载扣除配套用电和目标后的余量 ","Rated margin after loads and target "),W.service_rate(k,v.rated_margin),
          tr("。FP 未计入新增物流耗电。机械臂需要启动供电，持续净输出取决于实际燃料、蒸汽和负载。",". FP excludes added logistics. Inserters need startup power. Sustained net export depends on fuel, steam and load.")},GOLD,w)
        if v.minimum_shortfall>0.001 then
          label(parent,{"",tr("按计划供料，长期供电至少缺少 ","At the planned feed rate, sustained operation is short by at least "),W.service_rate(k,v.minimum_shortfall),
            tr("，尚未计机械臂动作。不能保证持续达产。"," before inserter motion. Sustained delivery is unverified.")},GOLD,w)
        end
      elseif k=="custom-silo-part" or k=="custom-silo-rocket" then
        label(parent,tr("组件在井内装配，装满后须发射才能继续生产。这里显示的是装配能力。","Parts stay in the silo. Launch the rocket to resume production once full. Rates describe assembly capacity."),GOLD,w)
      elseif k:match("^custom%-research%-") then
        label(parent,tr("请选择相应研究周期和科技包的科技。研究点随研究进度交付，实际耗包取决于当前科技。","Select a technology with matching research time and packs. Research points accrue as research progresses. Actual pack use depends on the technology."),DIM,w)
      end
    end
    for k,q in pairs(m.consumption or {}) do
      local checked=entry.static and entry.static.inputs and entry.static.inputs[k]
      label(parent,{"",title(prototypes.fluid[k] and "fluid" or "item",k),tr("    净消耗目标 ","    Net intake target "),number(q)," /s",
        checked and tr("    核对 ","    Checked ")..number(checked).." /s" or ""},GREEN,w)
    end
    for k,q in pairs(m.targets) do
      local checked=entry.static and entry.static.outputs and entry.static.outputs[k]
      local extra=m.surplus and m.surplus[k] or 0
      local role=extra<=0 and tr("目标 ","Target ") or extra>=q and tr("副产物 ","Byproduct ") or tr("目标 ","Target ")..number(q-extra)..tr(" /s + 副产物 "," /s + byproduct ")
      local note={"",title(prototypes.fluid[k] and "fluid" or "item",k),"    "..role,number(extra>0 and extra or q)," /s",
        checked and tr("    核对 ","    Checked ")..number(checked).." /s" or ""}
      label(parent,note,GREEN,w)
      for i,v in ipairs(entry[a.mode] and entry[a.mode].windows or {}) do
        label(parent,tr("第 ","Window ")..i..tr(" 段    净产 ","    Net ")..number(v.net_manufactured and v.net_manufactured[k] or 0)..tr(" /s    交付 "," /s    Delivered ")..number(v.delivered and v.delivered[k] or 0).." /s",DIM,w)
      end
    end
    if entry.static and entry.static.max_residual then
      label(parent,tr("最大流量残差 ","Maximum flow residual ")..number(entry.static.max_residual).." /s",DIM,w)
    end
    if #(m.retention or {})>0 then
      label(parent,tr("厂内优先","Internal priority"),GOLD)
      for _,v in ipairs(m.retention) do
        local where=tr("第 ","Row ")..v.row..tr(" 行，第 ",", column ")..v.column..tr(" 列","")
        local policy=v.open_above and (tr("留底 ","Reserve ")..number(v.minimum)..tr("，库存高于 ",", above ")..number(v.open_above)..tr(" 时允许外排"," allow discharge")) or tr("优先回收后补料","Recycle before replenishing")
        if v.growth then
          policy=tr("每累计 ","Every ")..v.growth.period..tr(" 次完工可提前供应一手，库存高于 "," crafts, one hand can be supplied early. Above ")..number(v.open_above or v.consume_above)..tr(" 后放开供应"," allow unrestricted supply")
        end
        label(parent,{"",title(v.kind,v.material),"    ",where,"    ",policy},BLUE,w)
        if v.chest then
          label(parent,{"",title("entity",v.chest.name)," · ",title("quality",v.chest.quality)," × ",#v.boxes,
            tr("    每箱 ","    Each chest "),v.chest.slots,tr(" 格，每格 "," slots of "),v.chest.per_slot,
            tr(" 件，合计 "," items. Total "),v.capacity,tr(" 件"," items")},DIM,w)
        end
        if v.belt_reader then
          label(parent,tr("回流带末端的机器先启动，其余 ","The machine at the end of the return belt starts first. The other ")..#v.stages..tr(" 台按箱内和带上库存依次取料。"," machines take turns based on chest and belt inventory."),DIM,w)
        end
        if v.accumulation then
          local a=v.accumulation
          label(parent,{"",tr("自动积累 ","Auto-accumulate "),title("item",a.material)," × ",a.batch,
            (tr("。目标 %.6f%%，%d 次抽取内攒够的概率为 %.6f%%。为 ",". Target %.6f%%. Chance of collecting enough in %d draws: %.6f%%. Reserve for ")):format(a.target*100,a.rolls,a.success*100),
            title("item",v.material),tr(" 预留至少 "," · at least "),a.required,tr(" 件空间，共 "," items in "),#v.boxes,tr(" 个缓冲箱。"," buffer chests.")},DIM,w)
        end
        if v.stop_at then
          label(parent,tr("库存达到 ","At inventory ")..number(v.stop_at)..tr(" 时停止补料，降到该值以下自动恢复。",", replenishment stops and resumes below that level."),DIM,w)
        end
      end
    end
    if m.surplus_output then
      label(parent,tr("副产物集中外排 · ","Grouped byproducts · ")..(m.surplus_output=="top-right" and tr("右上角","Top right") or tr("右下角","Bottom right")),GOLD)
      for _,port in ipairs(m.ports) do
        if port.surplus then
          label(parent,{"",title(port.material_type or "item",port.item,port.temperature),"    "..directions[port.edge]..tr("出    第 "," out    Row ")..port.row..tr(" 行，第 ",", column ")..port.column..tr(" 列    ","    "),
            port.combined and tr("与成品合计 ","Including products ") or "",number(port.required_rate)," /s"},BLUE,w)
        end
      end
      label(parent,tr("请按出口流量持续接收，避免副产物堵塞生产线。","Keep collecting at the outlet rate so byproducts cannot block the line."),DIM,w)
    end
    label(parent,tr("原料入口","Inlets"),GOLD)
    for k,q in pairs(m.input_limits or {}) do
      label(parent,{"",title(c.form.supplies[k].kind,k),tr("    本厂进料上限 ","    Local input limit "),number(q)," /s"},BLUE,w)
    end
    for _,v in ipairs(m.input_balance or {}) do
      local measured=v.measured_deviation and tr("，实测最大偏差 ",", maximum measured deviation ")..number(v.measured_deviation).." /s" or ""
      label(parent,{"",title("item",v.material),"    ",v.count,tr(" 口均分，每口计划 "," equal inlets, each planned at "),number(v.per_port),tr(" /s，计划最大偏差 "," /s, maximum planned deviation "),number(v.max_deviation)," /s",measured},BLUE,w)
    end
    local count,step,axis
    for _,port in ipairs(m.ports) do
      if port.role=="input" then
        local out=port.continuation
        local text=directions[port.edge]..tr("进"," in")..(out and tr(""," → ")..directions[out.edge]..tr("出"," out") or "")
        if port.row then
          local side=port.edge=="left" or port.edge=="right"
          text=text..(side and tr(" 第 %d 行"," · row %d") or tr(" 第 %d 列"," · column %d")):format(side and port.row or port.column)
        end
        if port.lane then text=text..(port.lane=="left" and tr(" · 左带道"," · left lane") or tr(" · 右带道"," · right lane")) end
        local rate=port.capacity and (port.lane and tr("    单侧 ","    Lane ") or tr("    单带 ","    Belt "))..number(port.capacity).." /s"..(port.stack_height and tr("（"," (")..port.stack_height..tr(" 层）"," layers)") or "") or tr("    管道","    Pipe")
        local measured=port.measured_rate and tr("    实测 ","    Measured ")..number(port.measured_rate).." /s" or ""
        label(parent,{"",title(port.material_type or "item",port.item,port.temperature),"    ",text,tr("    本座计划 ","    Local plan "),number(port.required_rate)," /s",out and "" or rate,measured},BLUE,w)
        if port.full_speed_draw then
          local excess=port.full_speed_excess or 0
          local warning=excess>1e-7 and tr("，超过入口运力 ",", exceeding inlet capacity by ")..number(excess).." /s" or ""
          label(parent,tr("    按当前分配同时满速取料约 ","    Estimated draw at simultaneous full speed ")..number(port.full_speed_draw).." /s"..warning,excess>1e-7 and GOLD or DIM,w)
        end
        if out then
          local vertical=port.edge=="top" or port.edge=="bottom"
          count=math.min(count or out.copies,out.copies)
          axis,step=vertical and tr("上下","Vertical") or tr("左右","Horizontal"),vertical and m.height or m.width
          label(parent,tr("满带 ","Full belt ")..number(out.capacity)..tr(" /s    本座后剩余 "," /s    Remaining ")..number(out.remaining)..tr(" /s    该带理论供 "," /s    Supports up to ")..out.copies..tr(" 座"," copies"),DIM,w)
        end
      end
    end
    if count then label(parent,tr("按完整布局","Full layout · ")..axis..tr("每 "," tiling every ")..step..tr(" 格拼接    ·    贯通带理论共供 "," tiles    ·    Through belts support up to ")..count..tr(" 座，含本座。"," copies including this one."),GREEN,w) end
    for _,rule in ipairs(m.reserves or {}) do
      label(parent,{"",title("fluid",rule.fluid),tr("    读数高于 ","    Above "),rule.minimum,tr(" 时允许 ",", allow "),#rule.consumers,tr(" 台设备消耗余量"," machines to use surplus")},GOLD,w)
      if #(rule.meters or {})>0 then
        label(parent,tr("其中 ","Of these, ")..#rule.meters..tr(" 台还按计划加工速率取料，给外排保留计划份额。"," also draw at the planned rate to preserve the export share."),DIM,w)
      end
    end
    if m.branch_flows and #m.branch_flows>0 then
      label(parent,tr("分流器负载（每秒）","Splitter load per second"),GOLD)
      for _,v in ipairs(m.branch_flows) do
        label(parent,{"",title("item",v.key),"    #",v.splitter,tr("    流入 ","    In "),number(v.incoming),
          v.balanced and tr("    均分支路 ","    Equal split ") or tr("    优先支路 ","    Priority "),number(v.rate),
          tr("    继续供给 ","    Onward "),number(v.onward)},BLUE,w)
      end
    end
    if m.sizing and m.sizing.changes and #m.sizing.changes>0 then
      label(parent,tr("同一布局的设备调整    定级前 → 实际安装（实体数）","Equipment changes on this layout    Before sizing → Installed (entities)"),GOLD,w)
      local function part(v)
        if v.quality=="normal" then return title("entity",v.name) end
        return {"",title("entity",v.name)," · ",title("quality",v.quality)}
      end
      for _,v in ipairs(m.sizing.changes) do
        label(parent,{"",part(v.from),"  →  ",part(v.to)," × ",v.count},BLUE,w)
      end
      local us=m.construction.sizing_saved_us
      if type(us)=="number" then
        label(parent,(us<0 and tr("增加建造工时 ","Added construction time ") or tr("节省建造工时 ","Construction time saved "))..number(math.abs(us)/1000000)..tr(" 秒"," s"),DIM,w)
      else
        label(parent,tr("调整前后的未估价项目不同或缺少建造数据，仅列数量。","Only quantities are shown because prices are missing or unpriced items differ."),DIM,w)
      end
    end
    if next(m.construction.raw) then
      label(parent,tr("全厂基础资源（所有产地）","Factory raw resources (all origins)"),GOLD,w)
      for k,v in pairs(m.construction.raw) do
        local kind,name=k:match("^([^/]+)/(.+)$")
        label(parent,{"",title(kind,name)," × ",number(v)},DIM,w)
      end
    end
    label(parent,tr("全厂建造清单","Factory bill of materials"),GOLD,w)
    for _,v in ipairs(m.construction.items) do
      label(parent,{"",title("item",v.name),v.quality=="normal" and "" or " · "..v.quality," × ",v.count},DIM,w)
    end
    label(parent,tr("本次结果    ","Current result    ")..m.sig:sub(1,16)..tr("    ·    复核使用同一蓝图。调整参数后请重新编译。","    ·    Verification reuses this blueprint. Recompile after changing settings."),DIM,w)
  end
  local function progress(c)
    if game.tick_paused and not c.game_port then
      return tr("游戏已暂停。若仍在等待首次连接，请点刷新进度。","Game paused. If still connecting, click Refresh.")
    end
    local prefix=game.tick_paused and tr("游戏已暂停    ·    ","Game paused    ·    ") or ""
    if c.stage then
      local detail=""
      local g=c.progress
      if g then
        detail=(tr("    已试排 %d 次    搜索完成 %d/%d 批","    %d tries    %d/%d batches complete")):format(g.attempts,g.completed,g.batches)
      end
      return prefix..(tr("计算中  %.1f 秒    ","Computing  %.1f s    ")):format(c.elapsed/1000)..c.stage..detail
    end
    local p=c.pending
    if not p then return "" end
    local msg=prefix..(stages[p.operation] or tr("等待本机后端响应","Waiting for the local backend"))
    local download=p.download
    if download then return msg..tr("    接收第 ","    Receiving page ")..download.next..tr(" 页"," ") end
    if p.pages>1 then return msg..tr("    第 ","    Page ")..p.page.." / "..p.pages..tr(" 页"," ") end
    return msg
  end

  function B.draw(body,player,w)
    local c=C.players[player.index]
    local active=C.busy(c)
    if c and c.form then
      local tabs=row(body)
      if c.tab=="report" and not c.result then c.tab="layout" end
      for _,v in ipairs(pages) do
        if (v[1]~="stock" or next(c.form.consumers)) and (v[1]~="report" or c.result) then
          local b=button(tabs,v[2],"cc_page",v[1])
          b.toggled=v[1]==c.tab
          b.enabled=not active
        end
      end
    end
    local box=body.add{type="frame",direction="vertical",style="fcc_canvas"}
    box.style.padding=12
    box.style.horizontally_stretchable=true
    box.style.vertically_stretchable=true
    local scroll=box.add{type="scroll-pane",horizontal_scroll_policy="never",vertical_scroll_policy="auto"}
    scroll.style.horizontally_stretchable=true
    scroll.style.vertically_stretchable=true
    local host=W.col(scroll)
    if Technology.preview(player) then
      label(host,tr("已允许规划未解锁内容。实际生产仍受当前科技限制。","Planning includes unresearched options. Production still requires the relevant research."),GOLD,w-24)
    end
    if c and c.form then
      if c.tab=="report" then report(host,c,w-20)
      else F.draw(host,c,w-20) end
      host.enabled=not active
    else
      label(host,tr("本机编译","Compile"),GOLD).style.font="heading-1"
      label(host,tr("编译使用已导入的规划和当前游戏的机器、插件与物流设备。修改 Planner 后请先点击「同步 FP 规划」。","Compilation uses the imported plan and current machines, modules and transport equipment. Click Sync FP plan after changes in Planner."),DIM,w-24)
      if not c or c.error then
        local port=player.mod_settings[Transport.setting].value
        label(host,tr("1. 首次使用时，把 --enable-lua-udp 18434 加入游戏启动选项并重启游戏。游戏端口须与后端不同。","1. Add --enable-lua-udp 18434 to Factorio's launch options once and restart the game. Use separate game and backend ports."),DIM,w-24)
        label(host,tr("2. 单独启动配套的 FactoryCC 后端并保持运行。Windows 上双击解压后的 FactoryCC.exe。","2. Start the matching FactoryCC backend separately and keep it running. On Windows, extract the ZIP and double-click FactoryCC.exe."),BLUE,w-24)
        label(host,tr("3. 确认后端监听 UDP ","3. Check that the backend listens on UDP ")..port..tr("，再点击「连接后端」。无需开启 HTTP。"," and click Connect. HTTP is optional."),BLUE,w-24)
      end
    end
    local footer=row(body)
    footer.style.horizontally_stretchable=true
    if c and c.error then
      inlet_plans(host,c.inlet_plans,w-20)
      local l=label(footer,c.error,c.notice and GOLD or RED,w-(c.retry and 200 or 145))
      l.style.maximal_height=60
      l.tooltip=c.error
      W.fill(footer)
      if c.retry then button(footer,tr("重试","Retry"),"cc_resume") end
      if not c.notice and (not c.form or c.retry) then button(footer,tr("重新连接","Reconnect"),"cc_connect") else button(footer,tr("知道了","Dismiss"),"cc_ok") end
    elseif active then
      footer.name="status"
      local stage=label(footer,progress(c),BLUE,w-110)
      stage.name="stage"
      stage.tooltip=tr("每个独立起点的每轮搜索算一批。每批耗时不同，搜索后还要复核蓝图。","Each round at each start counts as one batch. Times vary by batch. Verification follows the search.")
      W.fill(footer)
      button(footer,tr("刷新进度","Refresh"),"cc_refresh",nil,tr("收取本机后端的应答，继续当前任务。游戏保持原来的暂停状态。","Receive replies and continue the current job without changing the game's pause state."))
    elseif not c or not c.form then
      button(footer,tr("连接后端","Connect"),"cc_connect",nil,nil,"fcc_import")
    else
      F.accept(footer,c)
      W.fill(footer)
      if c.tab=="report" then
        button(footer,tr("复核原图","Verify again"),"cc_verify")
        button(footer,tr("拿取蓝图","Take blueprint"),"cc_take",nil,tr("加入剪贴板并预览，放置位置由你决定。","Copy to the clipboard and preview. You choose where to place it."),"fcc_import").enabled=C.deliverable(c)
      else
        button(footer,tr("编译蓝图","Compile blueprint"),"cc_compile",nil,tr("按已导入的规划及设置提交新任务。","Submit a new job with the imported plan and settings."),"fcc_import")
      end
    end
  end

  function B.progress(frame,c)
    local bar=frame.body.status
    if bar then bar.stage.caption=progress(c) end
  end

  function B.act(player,s,action,id)
    local c=C.players[player.index]
    if action=="cc_connect" then C.connect(player,s)
    elseif action=="cc_disconnect" then C.drop(player.index)
    elseif not c then return
    elseif action=="cc_resume" then C.resume(player,s,c)
    elseif action=="cc_refresh" then C.advance(player,s,c)
    elseif C.busy(c) then return
    elseif action=="cc_ok" then c.error=nil
    elseif action=="cc_page" then c.tab=id c.error=nil
    elseif action=="cc_compile" then C.submit(player,s,c,{op="compile",settings=F.settings(c),accept=c.accept})
    elseif action=="cc_take" then C.submit(player,s,c,{op="blueprint"})
    elseif action=="cc_verify" then C.submit(player,s,c,{op="verify",accept=c.accept}) end
  end
  return B
end)
