local C=require("scripts.client")
local F=require("scripts.form")
local W=require("scripts.widgets")
local B={}
local row,label,button,title,number=W.row,W.label,W.button,W.title,W.number
local GOLD,DIM,GREEN,BLUE=W.GOLD,W.DIM,W.GREEN,W.BLUE
local RED={1,0.55,0.45}
local directions={left="左",right="右",top="上",bottom="下"}
local stages={hello="正在连接本机后端",prepare="正在传输计划与设备目录",compile="正在提交编译任务",
  verify="正在提交复核任务",blueprint="正在接收蓝图"}
local pages={{"layout","方案"},{"inputs","原料入口"},{"devices","物流设备"},
  {"stock","库存分流"},{"search","搜索"},{"report","编译结果"}}

local function body_size(v)
  return "主体面积 "..v.body_area.." 格（"..v.body_span[1].." × "..v.body_span[2].."）"
end
local function full_size(v)
  return "完整布局 "..v.width.." × "..v.height.."（"..v.area.." 格）"
end

local reasons={no_catalog="快照缺少建造配方",no_placement="缺少放置物品",quality="品质未估价",no_supply="本星球无可用配方或采集路径"}
local function labor(cost,variable)
  if not cost.captured or not next(cost.raw) then return "未估价" end
  return number((variable and cost.variable_us or cost.total_us)/1000000).." 秒"
end
local function quote(parent,m,w)
  local cost,b,p=m.construction,m.selection,m.rated_power
  local modes={none="无信号",minimal="最少信号",auto="自动",strong="强控制"}
  label(parent,"信号网络    "..modes[m.signals.mode].."    红绿线 "..m.signals.links.." 条",BLUE,w)
  label(parent,"布局用料 "..labor(cost,true).."    全厂已估 "..labor(cost),BLUE,w)
  if b and b.cost_loss then
    label(parent,"与本次可行方案的单项最低值相比，面积多 "..number(b.area_loss*100).."% ，布局用料工时多 "..number(b.cost_loss*100).."%。取两项中较大的差距最小的方案。",DIM,w)
  elseif b then
    label(parent,cost.captured and "候选用料缺少可比较的工时，只比较主体面积。" or "快照缺少建造配方，请从游戏重新导出。",GOLD,w)
  end
  label(parent,"额定负载 "..number(p.watts/1e6).." MW    机器 "..number(p.machines/1e6).." MW    插件塔 "..number(p.beacons/1e6).." MW    物流与控制 "..number(p.logistics/1e6).." MW",BLUE,w)
  if p.unrated>0 then label(parent,"缺少 "..p.unrated.." 个控制器的功率。",GOLD,w) end
  if cost.captured then
    label(parent,"工时为标准采集设备的工作秒数。布局用料包括插件塔、塔内插件、进出料和电网。"
      ..(m.beacons and m.beacons.joint and "联合优化还计入机器和机内插件。" or "机器及机内插件仅计入全厂清单。"),DIM,w)
  end
  if #cost.unpriced>0 then
    label(parent,"未估价    "..#cost.unpriced.." 种",GOLD,w)
    for _,v in ipairs(cost.unpriced) do
      label(parent,{"",title(v.reason=="no_placement" and "entity" or "item",v.name),
        v.quality=="normal" and "" or " · "..v.quality," × ",v.count,"    ",reasons[v.reason]},DIM,w)
    end
  end
end
local function report(parent,c,w)
  local r=c.result
  local m,a=r.summary,r.assessment
  local entry=a.attempts[#a.attempts]
  if r.rechecking then
    label(parent,"本次复核未完成。以下为上次验收记录，复核通过后可取图。",RED,w)
  end
  local heading=label(parent,"综合推荐    "..body_size(m),GOLD,w)
  heading.style.font="heading-1"
  heading.tooltip=F.area_note
  label(parent,"编译构建    "..m.compiler.build,DIM,w).tooltip=m.compiler.commit
  label(parent,full_size(m).."    机器 "..m.machines.."    实体 "..m.entities,DIM,w)
  label(parent,"主体排除物品入口专用的两个地下带端点和常量运算器，保留电杆等设施。拼接按完整布局计算。",DIM,w)
  quote(parent,m,w)
  if m.beacons then
    local b=m.beacons
    label(parent,"插件塔 "..b.count.." 座    塔内插件 "..b.modules.." 个    占地 "..b.tiles.." 格    耗电 "..number(b.watts/1000000).." MW",BLUE,w)
    label(parent,"已核对 "..b.machines.." 台受影响机器，共 "..b.connections.." 次覆盖。每座平均服务 "..number(b.average).." 台，最多 "..b.maximum.." 台。",DIM,w)
    for _,line in ipairs(b.lines) do
      local counts={}
      for _,v in ipairs(line.coverage) do counts[#counts+1]=v.hits.." 塔 × "..v.machines.." 台" end
      label(parent,{"",title("recipe",line.recipe),"    规划 ",line.planned_machines," 台 × ",line.reference," 塔    实际 ",table.concat(counts,"、"),"    计划 ",number(60*line.planned),
        " / 产能 ",number(60*line.capacity)," 批/分"},BLUE,w)
    end
  end
  if m.shape then
    local target=m.shape.target
    local note="自动紧凑"
    if target and target>0 then
      note="目标 "..number(target).." ∶ 1    "..(m.shape.band==0 and "位于首选比例区间" or "超出首选比例区间")
    end
    label(parent,"主体宽高比 "..number(m.body_span[1]/m.body_span[2]).." ∶ 1    "..note,DIM,w).tooltip=
      "外形偏好综合考虑主体和生产物流范围。后者还会排除电杆与控制设施。"
  end
  if m.power then
    label(parent,"供电设施 "..m.power.poles.." 座    物流分支 "..m.branches.." 条",DIM,w)
  end
  if m.power and m.power.installed then
    for k,count in pairs(m.power.installed) do label(parent,{"",title("entity",k)," × ",count},BLUE,w) end
  end
  if m.profile then
    local p=m.profile
    label(parent,"联合优化    "..p.partitions.." 种分组    "..p.structures.." 种结构    "..p.valid.." 个可行方案    "..number(p.total_ms).." ms",DIM,w)
    if p.allocation then
      label(parent,("预算 %d 次 · %d 线程 · 每组上限 %d 台 · 种子 %d"):format(p.allocation.budget,p.config.workers,p.limit,p.config.seed),DIM,w)
      for _,row in ipairs(p.allocation.rounds or {}) do
        label(parent,("第 %d 轮  %s  试排 %d 次，通过 %d 次  %s ms"):format(row.round,table.concat(row.limits," / "),row.attempts,row.verified,number(row.elapsed_ms)),DIM,w)
        label(parent,row.reason..(row.stop and "。"..row.stop or ""),DIM,w)
      end
    end
  end
  if m.exchange then
    local e=m.exchange
    label(parent,"联合改线试探 "..e.probes.." 次    接受 "..e.accepted.." 次",DIM,w)
  end
  if m.fluid_networks then
    local joins=0
    for _,net in ipairs(m.fluid_networks) do joins=joins+net.direct end
    label(parent,("独立流体网络 %d 个，设备直连 %d 处。已逐网核对流量。"):format(#m.fluid_networks,joins),BLUE,w)
  end
  if m.freshness then
    label(parent,"保质期与等待",GOLD,w)
    for k,t in pairs(m.freshness) do
      label(parent,{"",title("item",k),t.conditional and " · 未填入口按满鲜估算" or "",
        ("  起点 %.2f%%，抵达 %.2f%%，剩余 %.2f 秒"):format(100*t.start,100*t.arrival,t.remaining_seconds)},BLUE,w)
      label(parent,("运输 %.2f 秒，批量等待 %.2f 秒，满带约 %.2f 秒。"):format(t.travel_seconds,t.waiting_seconds,t.full_belt_seconds),DIM,w)
      for _,c in ipairs(t.controls or {}) do
        label(parent,("设备 %d 读取整条传送带，库存低于 %d 时开机。"):format(c.machine,c.below),DIM,w)
      end
      local q=t.research
      if q then
        label(parent,("折合满鲜 %.5g 个/秒，供料需 %.5g 个/秒，最低入口新鲜度 %.2f%%。"):format(q.equivalent_rate,q.required_rate,q.minimum_entry*100),GOLD,w)
        for _,v in ipairs(q.curve) do
          label(parent,("入口 %g%%  %s"):format(v.entry*100,v.required_rate and (number(v.required_rate).." 个/秒") or "抵达前过期"),v.feasible and DIM or RED,w)
        end
      end
    end
    for _,q in ipairs(m.cleanup or {}) do
      label(parent,{"","保持清理口畅通  ",title("item",q.item),"  ",directions[q.edge],"侧 第 ",q.row," 行，第 ",q.column," 列"},GOLD,w)
    end
  end
  if m.variability then
    local v=m.variability
    label(parent,"随机产出与库存 · "..v.seconds.." 秒",GOLD,w)
    label(parent,"平均供需相等时，有限缓存仍有断料和积压风险。极端产量用于比较，冷启动没有预填库存。",DIM,w)
    for k,t in pairs(v.materials) do
      label(parent,{"",title("item",k),"  产量标准差 ",number(t.deviation),"，可用库存上限 ",number(t.buffer)},BLUE,w)
      if t.empty_from_full_seconds and t.full_from_empty_seconds then
        label(parent,("持续最低产量下从满到空 %.2f 秒，持续最高产量下从空到满 %.2f 秒。"):format(
          t.empty_from_full_seconds,t.full_from_empty_seconds),DIM,w)
      end
    end
    for _,t in ipairs(v.covariance) do
      label(parent,{"",title("item",t.a)," 与 ",title("item",t.b)," 单次常规完工的协方差为 ",number(t.normal)},DIM,w)
    end
  end
  if m.simulation then
    local t=m.simulation
    label(parent,("离散事件模拟 · %d 秒 · 种子 %d"):format(t.seconds,t.seed),GOLD,w)
    label(parent,(t.requires_charge and "仅投入声明的启动量。" or "从空线启动。")..
      "按物料汇总库存和在途量，假定清理口畅通。样本不能替代实机验收。",DIM,w)
    if t.truncated then label(parent,"达到事件上限，已排除未跑完的样本。计划 "..t.requested.." 次，完成 "..t.trials.." 次。",RED,w) end
    if t.first_batch_seconds then label(parent,"自动积累首批原料平均用时 "..number(t.first_batch_seconds).." 秒。",DIM,w) end
    label(parent,("%d / %d 次进入持续观察，启动时限 %.1f 秒。"):format(t.steady,t.trials,t.cold_limit),BLUE,w)
    if t.steady>0 then
      label(parent,("平均准备 %.1f 秒。断料 %d 次，堵料 %d 次，过期 %d 次。有恢复 %d 次，结束时仍等待 %d 次。均按样本计。")
        :format(t.ramp_seconds,t.shortage,t.blocked,t.spoiled,t.recovered,t.pending),DIM,w)
      for k,v in pairs(t.materials) do
        label(parent,{"",title("item",k),"  最长等待 ",number(v.longest_seconds)," 秒，峰值库存 ",number(v.peak),
          v.delivered_per_second and "，模拟交付 "..number(v.delivered_per_second).."/秒" or ""},BLUE,w)
      end
    end
    if t.restart then
      local q=t.restart
      label(parent,("另测暂停取料 %.1f 秒。"):format(q.pause_seconds)..(q.truncated and "未完成恢复观察。" or
        "过期约 "..number(q.expired).." 件，恢复需求后"..(q.restarted and "已重新取料。" or "未观察到全部恢复。")),DIM,w)
    end
    local u=m.runtime_selection
    if u then label(parent,"复核 "..#u.compared.." 个候选。"..(u.changed and "按启动和库存表现调整了推荐。" or "保留面积和工时综合推荐。"),DIM,w) end
  end
  if m.adjustable_arms and m.adjustable_arms>0 then
    label(parent,("可调机械臂 %d 只    转角 ≤90° 的有 %d 只，其中 ≤45° 的有 %d 只"):format(
      m.adjustable_arms,m.arms_le_90,m.arms_le_45),BLUE,w).tooltip="按蓝图实际取放点计算夹角，包含传送带侧偏移。"
  end
  if m.direct_transfers then
    local d=m.direct_transfers
    label(parent,"机器直插 "..d.count.." 只，转角 ≤90° 的有 "..d.le_90.." 只，计划合计 "..number(d.rate).." 件/s",BLUE,w)
  end
  if m.startup and #m.startup>0 then
    label(parent,"启动前准备",GOLD)
    local group,list={},{}
    for _,v in ipairs(m.startup) do
      if v.kind=="fluid" then
        label(parent,{"",title("fluid",v.material),"    顶边左起第 ",v.column," 格，",number(v.temperature)," °C。罐内达到 ",v.threshold," 后停泵，含 ",number(v.margin)," 余量。实际投料还包括管网与机器存量。停泵后请断开外源。"},BLUE,w)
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
    local function location(v) return "第 "..v.column.." 列、第 "..v.row.." 行" end
    if net then
      label(parent,"蓝图自带 "..#net.roboports.." 座机器人指令平台。按左上角起算，在"..location(net).."的被动供货箱放入下列启动料，在"..location(net.robot_entry).."的平台放入 "..net.robots.." 架物流机器人。",BLUE,w)
      label(parent,"无需厂外物流覆盖。如需保持独立，请让本厂物流区与其他物流网分开。",DIM,w)
    end
    for _,v in ipairs(list) do
      local total=v.n*v.count
      local action
      if v.mode=="request" then
        action="集中供货箱共放 "..total.." 件，自动配送到 "..v.n.." 个申请箱。"
      elseif v.n==1 then
        action="左上角起算，"..location(v).."的木箱放 "..total.." 件。"
      else
        action=v.n.." 个木箱，每箱 "..v.count.." 件，共 "..total.." 件。按标识手动放入一次。"
      end
      label(parent,{"",title("item",v.item),"    ",action},BLUE,w)
      F.startup_reason(parent,v.blocked_sources,w)
    end
  end
  local mode=a.mode=="static" and "静态复核" or a.mode=="cold" and "FB 冷启动" or "FB 热启动"
  label(parent,mode..(a.passed and "通过" or "未通过").."    ·    "..#a.attempts.." 次验收    ·    任务耗时 "..number(r.elapsed_ms).." ms",
    a.passed and GREEN or RED,w).tooltip=m.sig
  if entry.static then
    local check=entry.static
    label(parent,(check.checker or "")..(check.ratio and "    达成率 "..number(check.ratio*100).."%" or ""),DIM,w)
    for _,k in ipairs(check.expected_products or {}) do
      label(parent,{"",title(prototypes.fluid[k] and "fluid" or "item",k)," 产量有波动，静态复核按长期平均值计算。"},GOLD,w)
    end
  end
  if a.mode=="static" then
    label(parent,"静态复核核对稳态供需和实际供货路径。启动、堵塞与库存波动仍需实测。",DIM,w)
  else
    for i,step in ipairs(a.attempts) do
      local passed=step[a.mode] and step[a.mode].passed and (not step.control or step.control.passed)
      label(parent,"第 "..i.." 个方案    主体 "..step.body_area.." 格    完整布局 "..step.area.." 格    "..(passed and "通过" or "未通过"),passed and GREEN or RED,w)
      for _,v in ipairs(step[a.mode] and step[a.mode].errors or {}) do label(parent,v,RED,w) end
      for _,v in ipairs(step.control and step.control.errors or {}) do label(parent,v,RED,w) end
    end
  end
  label(parent,"对外输出",GOLD)
  for k,v in pairs(m.services or {}) do
    label(parent,{"",title("entity",k),"    计划 ",W.service_rate(k,v.planned),"    实装额定 ",W.service_rate(k,v.installed)},GREEN,w)
    if k=="custom-electric-power" then
      label(parent,"这里显示发电机额定总功率。电动机械臂需要启动供电，实际发电量取决于燃料、蒸汽和电网负载。",DIM,w)
    elseif k:match("^custom%-research%-") then
      label(parent,"请选择相应研究周期和科技包的科技。研究点随研究进度交付，实际耗包取决于当前科技。",DIM,w)
    end
  end
  for k,q in pairs(m.targets) do
    local checked=entry.static and entry.static.outputs and entry.static.outputs[k]
    local extra=m.surplus and m.surplus[k] or 0
    local role=extra<=0 and "目标 " or extra>=q and "副产物 " or "目标 "..number(q-extra).." /s + 副产物 "
    local note={"",title(prototypes.fluid[k] and "fluid" or "item",k),"    "..role,number(extra>0 and extra or q)," /s",
      checked and "    核对 "..number(checked).." /s" or ""}
    label(parent,note,GREEN,w)
    for i,v in ipairs(entry[a.mode] and entry[a.mode].windows or {}) do
      label(parent,"第 "..i.." 段    净产 "..number(v.net_manufactured and v.net_manufactured[k] or 0).." /s    交付 "..number(v.delivered and v.delivered[k] or 0).." /s",DIM,w)
    end
  end
  if entry.static and entry.static.max_residual then
    label(parent,"最大流量残差 "..number(entry.static.max_residual).." /s",DIM,w)
  end
  if #(m.retention or {})>0 then
    label(parent,"厂内优先",GOLD)
    for _,v in ipairs(m.retention) do
      local where="第 "..v.row.." 行，第 "..v.column.." 列"
      local policy=v.open_above and ("留底 "..number(v.minimum).."，库存高于 "..number(v.open_above).." 时允许外排") or "优先回收后补料"
      if v.growth then
        policy="每累计 "..v.growth.period.." 次完工可提前供应一手，库存高于 "..number(v.open_above or v.consume_above).." 后放开供应"
      end
      label(parent,{"",title(v.kind,v.material),"    ",where,"    ",policy},BLUE,w)
      if v.belt_reader then
        label(parent,"回流带末端的机器先启动，其余 "..#v.stages.." 台按箱内和带上库存依次取料。",DIM,w)
      end
      if v.accumulation then
        local a=v.accumulation
        label(parent,{"","自动积累 ",title("item",a.material)," × ",a.batch,
          ("。目标 %.6f%%，%d 次抽取内攒够的概率为 %.6f%%。为 "):format(a.target*100,a.rolls,a.success*100),
          title("item",v.material)," 预留至少 ",a.required," 件空间，共 ",#v.boxes," 个缓冲箱。"},DIM,w)
      end
      if v.stop_at then
        label(parent,"库存达到 "..number(v.stop_at).." 时停止补料，降到该值以下自动恢复。",DIM,w)
      end
    end
  end
  if m.surplus_output then
    label(parent,"副产物集中外排 · "..(m.surplus_output=="top-right" and "右上角" or "右下角"),GOLD)
    for _,port in ipairs(m.ports) do
      if port.surplus then
        label(parent,{"",title(port.material_type or "item",port.item),"    "..directions[port.edge].."出    第 "..port.row.." 行，第 "..port.column.." 列    ",
          port.combined and "与成品合计 " or "",number(port.required_rate)," /s"},BLUE,w)
      end
    end
    label(parent,"请按出口流量持续接收，避免副产物堵塞生产线。",DIM,w)
  end
  label(parent,"原料入口",GOLD)
  for k,q in pairs(m.input_limits or {}) do
    label(parent,{"",title(c.form.supplies[k].kind,k),"    本厂进料上限 ",number(q)," /s"},BLUE,w)
  end
  for _,v in ipairs(m.input_balance or {}) do
    local measured=v.measured_deviation and "，实测最大偏差 "..number(v.measured_deviation).." /s" or ""
    label(parent,{"",title("item",v.material),"    ",v.count," 口均分，每口计划 ",number(v.per_port)," /s，计划最大偏差 ",number(v.max_deviation)," /s",measured},BLUE,w)
  end
  local count,step,axis
  for _,port in ipairs(m.ports) do
    if port.role=="input" then
      local out=port.continuation
      local text=directions[port.edge].."进"..(out and directions[out.edge].."出" or "")
      if port.row then text=text.." 第 "..((port.edge=="left" or port.edge=="right") and port.row.." 行" or port.column.." 列") end
      local rate=port.capacity and "    单带 "..number(port.capacity).." /s" or "    管道"
      local measured=port.measured_rate and "    实测 "..number(port.measured_rate).." /s" or ""
      label(parent,{"",title(port.material_type or "item",port.item),"    ",text,"    本座计划 ",number(port.required_rate)," /s",out and "" or rate,measured},BLUE,w)
      if out then
        local vertical=port.edge=="top" or port.edge=="bottom"
        count=math.min(count or out.copies,out.copies)
        axis,step=vertical and "上下" or "左右",vertical and m.height or m.width
        label(parent,"满带 "..number(out.capacity).." /s    本座后剩余 "..number(out.remaining).." /s    该带理论供 "..out.copies.." 座",DIM,w)
      end
    end
  end
  if count then label(parent,"按完整布局"..axis.."每 "..step.." 格拼接    ·    贯通带理论共供 "..count.." 座，含本座。",GREEN,w) end
  for _,rule in ipairs(m.reserves or {}) do
    label(parent,{"",title("fluid",rule.fluid),"    读数高于 ",rule.minimum," 时允许 ",#rule.consumers," 台设备消耗余量"},GOLD,w)
    if #(rule.meters or {})>0 then
      label(parent,"其中 "..#rule.meters.." 台还按计划加工速率取料，给外排保留计划份额。",DIM,w)
    end
  end
  if m.branch_flows and #m.branch_flows>0 then
    label(parent,"分流器负载（每秒）",GOLD)
    for _,v in ipairs(m.branch_flows) do
      label(parent,{"",title("item",v.key),"    #",v.splitter,"    流入 ",number(v.incoming),"    优先支路 ",number(v.rate),
        "    继续供给 ",number(v.onward)},BLUE,w)
    end
  end
  if next(m.construction.raw) then
    label(parent,"全厂基础资源    "..m.construction.planet,GOLD,w)
    for k,v in pairs(m.construction.raw) do
      local kind,name=k:match("^([^/]+)/(.+)$")
      label(parent,{"",title(kind,name)," × ",number(v)},DIM,w)
    end
  end
  label(parent,"全厂建造清单",GOLD,w)
  for _,v in ipairs(m.construction.items) do
    label(parent,{"",title("item",v.name),v.quality=="normal" and "" or " · "..v.quality," × ",v.count},DIM,w)
  end
  label(parent,"本次结果    "..m.sig:sub(1,16).."    ·    复核使用同一蓝图。调整参数后请重新编译。",DIM,w)
end
local function progress(c)
  if game.tick_paused and not c.game_port then
    return "游戏已暂停。若仍在等待首次连接，请点刷新进度。"
  end
  local prefix=game.tick_paused and "游戏已暂停    ·    " or ""
  if c.stage then
    local detail=""
    local g=c.progress
    if g then
      detail=("    已试排 %d 次    搜索完成 %d/%d 批"):format(g.attempts,g.completed,g.batches)
    end
    return prefix..("计算中  %.1f 秒    "):format(c.elapsed/1000)..c.stage..detail
  end
  local p=c.pending
  if not p then return "" end
  local msg=prefix..(stages[p.operation] or "等待本机后端响应")
  local download=p.download
  if download then return msg.."    接收第 "..download.next.." 页" end
  if p.pages>1 then return msg.."    第 "..p.page.." / "..p.pages.." 页" end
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
  if c and c.form then
    if c.tab=="report" then report(host,c,w-20)
    else F.draw(host,c,w-20) end
    host.enabled=not active
  else
    label(host,"本机编译",GOLD).style.font="heading-1"
    label(host,"编译使用已导入的规划和当前游戏的机器、插件与物流设备。修改 Planner 后请先点击「同步 FP 规划」。",DIM,w-24)
    label(host,"从已配置的 Steam 启动单人游戏时，FactoryCC 会自动连接本机后端。读取产线图无需连接。",BLUE,w-24)
  end
  local footer=row(body)
  footer.style.horizontally_stretchable=true
  if c and c.error then
    local l=label(footer,c.error,RED,w-(c.retry and 200 or 145))
    l.style.maximal_height=60
    l.tooltip=c.error
    W.fill(footer)
    if c.retry then button(footer,"重试","cc_resume") end
    if not c.form or c.retry then button(footer,"重新连接","cc_connect") else button(footer,"知道了","cc_ok") end
  elseif active then
    footer.name="status"
    local stage=label(footer,progress(c),BLUE,w-110)
    stage.name="stage"
    stage.tooltip="每个独立起点的每轮搜索算一批。每批耗时不同，搜索后还要复核蓝图。"
    W.fill(footer)
    button(footer,"刷新进度","cc_refresh",nil,"收取本机后端的应答，继续当前任务。游戏保持原来的暂停状态。")
  elseif not c or not c.form then
    button(footer,"连接本机后端","cc_connect",nil,nil,"fcc_import")
  else
    F.accept(footer,c)
    W.fill(footer)
    if c.tab=="report" then
      button(footer,"复核原图","cc_verify")
      button(footer,"拿取蓝图","cc_take",nil,"加入剪贴板并预览，放置位置由你决定。","fcc_import").enabled=C.deliverable(c)
    else
      button(footer,"编译蓝图","cc_compile",nil,"按已导入的规划及设置提交新任务。","fcc_import")
    end
  end
end

function B.progress(frame,c)
  local bar=frame.body.status
  if bar then bar.stage.caption=progress(c) end
end

function B.act(player,s,action,id)
  local c=C.players[player.index]
  if action=="cc_connect" or (action=="cc_open" and not c) then
    C.connect(player,s)
  elseif not c or action=="cc_open" then return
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
