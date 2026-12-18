local Locale=require("scripts.locale")
-- Only a view of the solved Planner data. Net IDs identify materials, not routes.
local P={}
local function name(x) return x and x.proto and x.proto.name end
local function quality(x) return x and x.quality_proto and x.quality_proto.name or "normal" end
local function modules(machine)
  local out={}
  for _,m in pairs(machine.module_set and machine.module_set.modules or {}) do
    out[#out+1]={name=name(m),quality=quality(m),amount=m.amount}
  end
  return out
end
local function valid(n) return type(n)=="number" and n>=0 and n<math.huge end

-- FP cancels a recipe's own returns before exporting its line ports.
-- Retain the original, unmodified recipe quantities for display only.
local function returns(line,temperatures,material)
  local recipe=prototypes.recipe[line.recipe]
  if not recipe then return end
  local found,ingredients={},recipe.ingredients
  for _,p in ipairs(recipe.products) do
    if p.type=="item" or p.type=="fluid" then
      local temp=p.type=="fluid" and (p.temperature or prototypes.fluid[p.name].default_temperature) or nil
      local selected=temperatures[p.name]
      local take=0
      for _,i in ipairs(ingredients) do
        if i.type==p.type and i.name==p.name and (not temp or ((not selected or temp==selected) and
            temp>=(i.minimum_temperature or -math.huge) and temp<=(i.maximum_temperature or math.huge))) then
          take=take+i.amount
        end
      end
      if take>0 then
        local n=material({proto={category=p.type,name=p.name},amount=0},temp)
        local v=found[n.id]
        if not v then
          v={net=n.id,line=line.id,take=take,give=0,minimum=0}
          found[n.id]=v
          line.returns[#line.returns+1]=v
          n.returns=n.returns or {}
          n.returns[#n.returns+1]=v
        end
        local chance=p.independent_probability or p.probability or 1
        local bounds=p.shared_probability
        if bounds and bounds.max then chance=chance*(bounds.max-bounds.min) end
        local lo,hi=p.amount or p.amount_min,p.amount or p.amount_max
        v.give=v.give+chance*((lo+hi)/2+(p.extra_count_fraction or 0))
        if chance==1 then v.minimum=v.minimum+lo end
      end
    end
  end
end

function P.parse(factory,tr)
  if not factory or not factory.top_floor then error(tr("请先在 Factory Planner 选择并求解工厂。","Select and solve a factory in Factory Planner first."),0) end
  local g={name=type(factory.name)=="string" and factory.name or "Factory Planner",lines={},nets={},
    devices=0,equivalent=0,skipped=0,other=0}
  local index={}
  local function material(v,temp)
    local n=name(v)
    local kind=v.proto and v.proto.category
    -- Planner models power, pollution etc. as synthetic entity products.
    local service=kind=="entity" and n and (n=="custom-electric-power" or n=="custom-silo-rocket" or n:match("^custom%-research%-%d+$"))
    if not service and kind~="item" and kind~="fluid" then g.other=g.other+1 return end
    if not n or not valid(v.amount) then error(tr("物料流量无效，请在 Factory Planner 中重新求解。","Invalid material rate. Solve the factory again in Factory Planner."),0) end
    -- Planner qualifies exported fluid names by temperature. Recipe
    -- ingredients keep the base name and specify it on the recipe instead.
    if kind=="fluid" and not prototypes.fluid[n] then
      local base,suffix=n:match("^(.+)|([^|]+)$")
      if base and prototypes.fluid[base] and tonumber(suffix) then n,temp=base,tonumber(suffix) end
    end
    local key=kind.."/"..n..(temp and "|"..temp or "")
    local net=index[key]
    if not net then
      net={id=#g.nets+1,name=n,kind=kind,temperature=temp,sources={},sinks={},supply=0,demand=0}
      g.nets[net.id]=net
      index[key]=net
    end
    return net
  end
  local function port(line,v,side,role,temp)
    if v.amount==0 then return end
    local net=material(v,temp)
    if not net then return end
    local incoming=side=="inputs"
    local endpoints=incoming and net.sinks or net.sources
    local p={net=net.id,line=line.id,amount=v.amount,role=role}
    endpoints[#endpoints+1]=p
    line[side][#line[side]+1]=p
    if incoming then net.demand=net.demand+v.amount else net.supply=net.supply+v.amount end
  end
  local function visit(floor,path)
    for i,l in ipairs(floor.lines or {}) do
      local here=path.."/"..(i-1)
      if l.active==false then g.skipped=g.skipped+1
      elseif l.class=="Floor" then visit(l,here)
      else
        local m=l.machine
        if not (name(l.recipe) and name(m) and valid(m.amount)) then
          error(tr("工序 ","Step ")..here..tr(" 缺少配方、设备或求解结果，请检查 Factory Planner。"," is missing a recipe, machine or solution. Check Factory Planner."),0)
        end
        if m.amount==0 then g.skipped=g.skipped+1
        else
          local line={id=#g.lines+1,path=here,recipe=name(l.recipe),machine=name(m),quality=quality(m),
            amount=m.amount,count=math.max(1,math.ceil(m.amount-1e-8)),inputs={},outputs={},returns={},modules=modules(m)}
          if l.beacon and name(l.beacon) then
            line.beacon={name=name(l.beacon),quality=quality(l.beacon),amount=l.beacon.amount,
              per=l.beacon.amount_per_machine,modules=modules(l.beacon)}
          end
          if m.fuel then line.fuel={name=name(m.fuel),amount=m.fuel.amount} end
          g.lines[line.id]=line
          g.devices=g.devices+line.count
          g.equivalent=g.equivalent+line.amount
          local temperatures=l.recipe.temperatures or {}
          for _,v in ipairs(l.ingredients or {}) do port(line,v,"inputs","ingredient",temperatures[name(v)]) end
          -- Planner stores fuel separately after subtracting it from the line inputs.
          if m.fuel and name(m.fuel) and valid(m.fuel.amount) and m.fuel.amount>0 then
            local key=name(m.fuel)
            local fluid=prototypes.fluid[key] or m.fuel.temperature~=nil
            port(line,{proto={name=key,category=fluid and "fluid" or "item"},amount=m.fuel.amount},"inputs","fuel",m.fuel.temperature)
          end
          for _,v in ipairs(l.products or {}) do port(line,v,"outputs","product") end
          for _,v in ipairs(l.byproducts or {}) do port(line,v,"outputs","byproduct") end
          returns(line,temperatures,material)
        end
      end
    end
  end
  visit(factory.top_floor,"floor")
  if #g.lines==0 then error(tr("未找到运行中的工序。请先在 Factory Planner 添加配方并完成求解。","No active steps. Add recipes in Factory Planner and solve the factory first."),0) end
  -- External ports belong to the whole factory, not each nested floor.
  -- "amount" on a product is what the solver delivers, not its requested rate.
  g.boundaries={}
  local function boundary(net,role,amount,target)
    local b={id=#g.lines+#g.boundaries+1,net=net.id,role=role,amount=amount,target=target}
    g.boundaries[#g.boundaries+1]=b
    net[role]=b
  end
  local function collect(rows)
    local totals={}
    for _,v in ipairs(rows or {}) do
      if valid(v.amount) and v.amount>1e-8 then
        local net=material(v)
        if net then totals[net.id]=(totals[net.id] or 0)+v.amount end
      end
    end
    return totals
  end
  local imports=collect(factory.top_floor.ingredients)
  -- Directed FP factories put actual net outputs on the top floor.
  -- An item entry is a goal, never another source of physical output.
  local directed=factory.items~=nil
  local floor=factory.top_floor
  local extra=collect(directed and floor.products or floor.byproducts)
  local allocated={}
  if directed then
    for _,v in ipairs(floor.products or {}) do
      if valid(v.target_amount) then
        local net=material(v)
        if net then allocated[net.id]=v.target_amount end
      end
    end
  end
  for _,v in ipairs(factory.items or factory.products or {}) do
    if not directed or (v.category=="product" and v.active~=false) then
      local net=material(v)
      if net then
        local d=v.definition or {}
        local target
        if d.type=="amount" and valid(d.amount) then target=d.amount
        elseif d.type=="belts" and d.belt_proto and d.belt_proto.name and valid(d.belt_count) then
          local belt=prototypes.entity[d.belt_proto.name]
          if belt and belt.belt_speed then target=d.belt_count*belt.belt_speed*480*(d.belt_stack or 1) end
        end
        local delivered=v.amount
        if directed then
          delivered=math.min(allocated[net.id] or v.amount,extra[net.id] or 0)
          extra[net.id]=(extra[net.id] or 0)-delivered
        end
        if delivered>1e-8 or (target or 0)>1e-8 then boundary(net,"goal",delivered,target) end
      end
    end
  end
  for _,net in ipairs(g.nets) do
    local input=imports[net.id] or 0
    local surplus=extra[net.id] or 0
    -- Older partial fixtures lack factory totals. Never infer a target from surplus.
    if factory.top_floor.ingredients==nil then input=net.demand-net.supply end
    if not directed and factory.top_floor.byproducts==nil then
      surplus=net.supply-net.demand-(net.goal and net.goal.amount or 0)
    end
    if input>1e-8 then boundary(net,"input",input) end
    if surplus>1e-8 then boundary(net,"surplus",surplus) end
  end
  return g
end
-- FP returns a freshly packed tree even when the factory hasn't changed.
-- Compare values, including module/quality, fluid temperature and targets,
-- without depending on key order or storing a second serialized export.
local function same(a,b)
  if a==b then return true end
  if type(a)~="table" or type(b)~="table" then return false end
  for k,v in pairs(a) do if not same(v,b[k]) then return false end end
  for k in pairs(b) do if a[k]==nil then return false end end
  return true
end
-- Neither Planner's private attachments nor its checklist belong to a
-- production plan. Don't cache them in the save or send them to the host.
local function strip_annotations(floor)
  for _,line in ipairs(floor.lines or {}) do
    line.comment,line.done=nil,nil
    if line.class=="Floor" then strip_annotations(line) end
  end
end
function P.read(player,s)
  local tr=Locale.text(player)
  if not (remote.interfaces["fp-interface"] or {}).export_current_factory then error(tr("未找到 Factory Planner 导出接口。","Factory Planner export interface not found."),0) end
  local packed=remote.call("fp-interface","export_current_factory",player.index)
  if packed then
    packed.notes,packed.blueprint_strings=nil,nil
    if packed.top_floor then strip_annotations(packed.top_floor) end
  end
  if packed and s and s.g and same(s.packed,packed) then
    return s.g,s.packed,P.context(player,s.g)
  end
  local graph=P.parse(packed,tr)
  return graph,packed,P.context(player,graph)
end
-- Invalidate cached snapshots when the force's construction recipes change.
local Snapshot=require("scripts.snapshot")
function P.context(player,g)
  local force=player.force
  local signature={force.index,force.inserter_stack_size_bonus,force.bulk_inserter_capacity_bonus,force.belt_stack_size_bonus,
    force.laboratory_speed_modifier,force.laboratory_productivity_bonus,
    storage.research_epoch and storage.research_epoch[force.index] or 0}
  if script.active_mods.bobinserters then
    for _,id in ipairs({"bob-long-inserters-1","bob-long-inserters-2","bob-more-inserters-1","bob-more-inserters-2","bob-near-inserters"}) do
      local t=force.technologies[id]
      signature[#signature+1]=t and t.researched and "y" or "n"
    end
  end
  for _,l in ipairs(g.lines) do
    local r=force.recipes[l.recipe]
    signature[#signature+1]=r and (r.enabled and "y" or "n")..r.productivity_bonus or "-"
  end
  return table.concat(signature,"/")
end
function P.capture(player,s)
  local tr=Locale.text(player)
  local snap=Snapshot.capture(s.packed,player.force,tr)
  local count=0
  for _ in pairs(snap.evaluated) do count=count+1 end
  local mismatch=tr("采集工序与当前工厂不一致，请检查 Factory Planner 的求解结果。","Captured steps differ from the factory. Check the Factory Planner solution.")
  if count~=#s.g.lines then error(mismatch,0) end
  for _,l in ipairs(s.g.lines) do
    local evaluated=snap.evaluated[l.path]
    local p=evaluated and evaluated.prototype
    if not p or p.name~=l.machine or not (evaluated.operation or snap.recipes[l.recipe]) or #p.blueprint_modules~=#l.modules then
      error(mismatch,0)
    end
    for i,m in ipairs(l.modules) do
      local x=p.blueprint_modules[i]
      if x.name~=m.name or x.count~=m.amount or x.quality~=m.quality then error(mismatch,0) end
    end
  end
  return snap
end
return P
