local Snapshot = {}
local capture_ports = require("scripts.fluid_ports")
local Catalog = require("scripts.catalog")
local Technology = require("scripts.technology")
local function prepare_surface(s,machines,margin)
  s.generate_with_lab_tiles=true
  local function request(x,y,w,h)
    -- Factorio generates whole 32-tile chunks. Only request the rectangles
    -- we measure, including the turned footprint of a non-square machine.
    for i=math.floor(x/32),math.ceil((x+w)/32)-1 do
      for j=math.floor(y/32),math.ceil((y+h)/32)-1 do
        s.request_to_generate_chunks({32*i,32*j},0)
      end
    end
  end
  for spec in pairs(machines) do
    local w,h=spec.width,spec.height
    request(-margin,-margin,w+2*margin,h+2*margin)
    if math.abs(w-h)>2*margin then request((w-h)/2,(h-w)/2,h,w) end
  end
  s.force_generate_chunk_requests()
end

function Snapshot.blocked_property(recipe,surface)
  for _,c in pairs(recipe.surface_conditions or {}) do
    local value=(surface or game.surfaces[1]).get_property(c.property)
    if (c.min and value<c.min) or (c.max and value>c.max) then return c.property end
  end
end

-- Intersect recipe and entity constraints using the installed planet data.
-- During export only the throwaway prototype surface is changed.
local function locations(recipe,entity,surface,tower)
  local conditions={}
  for _,p in ipairs{recipe,entity,tower} do
    for _,c in pairs(p.surface_conditions or {}) do conditions[#conditions+1]=c end
  end
  if #conditions==0 then return nil end
  local names={}
  for name,planet in pairs(game.planets) do
    local ok=true
    for _,c in ipairs(conditions) do
      local value=planet.prototype.surface_properties[c.property] or prototypes.surface_property[c.property].default_value
      if (c.min and value<c.min) or (c.max and value>c.max) then ok=false;break end
    end
    if ok then names[#names+1]=name end
  end
  if script.active_mods['space-age'] then
    local space={gravity=0,pressure=0,['magnetic-field']=0,['solar-power']=100}
    local ok=true
    for _,c in ipairs(conditions) do
      local v=space[c.property]
      if v==nil or (c.min and v<c.min) or (c.max and v>c.max) then ok=false;break end
    end
    if ok and #names==0 then names[1]='platform' end
  end
  table.sort(names)
  if names[1] then
    local props=names[1]=='platform' and {gravity=0,pressure=0,['magnetic-field']=0,['solar-power']=100} or game.planets[names[1]].prototype.surface_properties
    for _,c in ipairs(conditions) do
      surface.set_property(c.property,props[c.property] or prototypes.surface_property[c.property].default_value)
    end
  end
  return names
end

local function install_modules(tr,entity,plan)
  local modules={}
  for _,m in ipairs(plan.module_set and plan.module_set.modules or {}) do
    local item={name=m.proto.name,count=m.amount,quality=m.quality_proto and m.quality_proto.name or "normal"}
    local inv=entity.get_module_inventory()
    if not inv or inv.insert(item)~=item.count then
      error(entity.name..tr(" 未接受计划插件 "," rejected planned module ")..item.name.." × "..item.count,0)
    end
    local variants=Catalog.start().modules[item.name]
    if not variants or not variants[item.quality] then
      error(tr("无法读取计划插件效果 ","Missing module effects for ")..item.name.." / "..item.quality,0)
    end
    item.effects=variants[item.quality]
    modules[#modules+1]=item
  end
  return modules
end

local function working_speed(machine)
  if machine.type~="lab" then return machine.crafting_speed end
  local effects=machine.effects or {}
  return machine.prototype.get_researching_speed(machine.quality)*(1+machine.force.laboratory_speed_modifier)
    *math.max(0.2,1+(effects.speed or 0))
end

local function beacon_geometry(tr,plan,proto)
  local n=plan.amount
  local quality=plan.quality_proto and plan.quality_proto.name or "normal"
  local radius=proto.get_supply_area_distance(quality)
  local side=proto.tile_width
  if n%1~=0 or n<1 or n>256 or side~=proto.tile_height or not proto.electric_energy_source_prototype
    or radius%1~=0 or radius<1 or radius>64 then
    error(tr("无法按网格验证插件塔 ","Cannot verify beacon ")..proto.name..tr(" 的范围、供电或数量。"," range, power or count on the grid."),0)
  end
  return quality,radius,side
end

-- FP's amount is the number affecting EACH machine. amount_per_machine
-- is an estimate for electricity accounting. Measure the actual combination
-- on this disposable surface so game profiles and quality apply exactly once.
local function measure_beacons(tr,machine,plan,proto,recipe,research,record,alternates)
  local placed={}
  if not proto then return nil,placed end
  local n=plan.amount
  local quality,radius,side=beacon_geometry(tr,plan,proto)
  local w,h=machine.prototype.tile_width,machine.prototype.tile_height
  -- Measure a discrete response curve in the actual mod set. Speed is
  -- not linear in tower count. Keep the requested reading as an anchor.
  local modules
  local profile={}
  local source=machine.prototype.electric_energy_source_prototype
  local limit=source and 256 or n
  local function reading()
    if not source or machine.beacons_count~=#placed then return end
    local effects=machine.effects or {}
    local active=machine.prototype.get_max_energy_usage(machine.quality)*60*math.max(0.2,1+(effects.consumption or 0))
    return {count=#placed,speed=working_speed(machine),watts=active+source.drain*60,
      bonus=math.min(machine.productivity_bonus+research,recipe.maximum_productivity or math.huge),
      quality_probability=math.max(0,effects.quality or 0)}
  end
  local function measure()
    local v=reading()
    if not v then return end
    profile[#profile+1]=v
    if record and #placed>0 then record(v) end
    -- One real receiver, with the actual modules and quality. Swapping
    -- inventories preserves geometry and the game's non-linear attenuation.
    if #placed<2 then return end
    for _,alt in ipairs(alternates or {}) do
      for j=1,#placed-1 do
        local t=placed[j]
        t.get_module_inventory().clear()
        install_modules(tr,t,alt.plan)
        local sample=reading()
        if sample then alt.record(sample,j) end
      end
      for j=1,#placed-1 do
        local t=placed[j]
        t.get_module_inventory().clear()
        install_modules(tr,t,plan)
      end
    end
  end
  measure()
  local function add(x,y)
    if #placed>=limit or (x+side>0 and x<w and y+side>0 and y<h) then return end
    local t=machine.surface.create_entity{name=proto.name,quality=quality,force=machine.force,
        position={x+side/2,y+side/2}}
    if not t then error(tr("无法测量插件塔 ","Cannot measure beacon ")..proto.name,0) end
    modules=install_modules(tr,t,plan)
    placed[#placed+1]=t
    measure()
  end
  -- Pack disjoint rings, starting with the outside corners. A standard
  -- 3x3 machine admits four towers on either side and two at either end.
  local lo,rx,ry=1-radius-side,w+radius-1,h+radius-1
  while #placed<limit and lo<=rx and lo<=ry do
    for x=lo,rx,side do
      add(x,lo)
      if ry-lo>=side then add(x,ry) end
    end
    for y=lo+side,ry-side,side do
      add(lo,y)
      if rx-lo>=side then add(rx,y) end
    end
    lo,rx,ry=lo+side,rx-side,ry-side
  end
  if record then
    for _,t in ipairs(placed) do t.destroy() end
    return
  end
  while #placed>n do table.remove(placed).destroy() end
  if #placed~=n or machine.beacons_count~=n or #machine.get_beacons()~=n then
    error(machine.name..tr(" 计划每台受 "," expects ")..n..tr(" 座 "," × ")..proto.name..tr(" 影响，实测仅有 "," per machine. Only ")..machine.beacons_count..tr(" 座生效。请核对范围和接收限制。"," were effective. Check range and receiver limits."),0)
  end
  local inv=placed[1].get_module_inventory()
  return {amount=n,quality=quality,radius=radius,profile=source and profile or nil,watts=proto.get_max_energy_usage(quality)*60,
          module_slots=inv and #inv or 0,module_inventory=defines.inventory.beacon_modules,
          prototype={type=proto.type,name=proto.name,width=side,height=side,blueprint_modules=modules}},placed
end

-- Use only configurations actually specified somewhere in this plan.
-- An explicit zero is different from a line with no tower requirement.
local function fields(tr,floor,surface,catalog)
  local sources,by_line,seen={},{},{}
  local machines,margin={},0
  local function add_source(b,key)
    local tower=prototypes.entity[b.proto.name]
    if not tower or tower.type~="beacon" then error(tr("插件塔原型已失效 ","Beacon prototype unavailable: ")..b.proto.name,0) end
    local quality,radius,side=beacon_geometry(tr,b,tower)
    margin=math.max(margin,radius+side-1)
    local sig={b.proto.name,quality}
    for _,m in ipairs(b.module_set and b.module_set.modules or {}) do
      sig[#sig+1]={m.proto.name,m.amount,m.quality_proto and m.quality_proto.name or "normal"}
    end
    local id=helpers.table_to_json(sig)
    if not seen[id] then
      seen[id]={key=key,plan=b,quality=quality}
      sources[#sources+1]=seen[id]
    end
    by_line[key]=seen[id]
  end
  local function scan(f,path)
    for i,line in ipairs(f.lines or {}) do
      local key=path.."/"..(i-1)
      if line.class=="Floor" then scan(line,key)
      elseif line.active~=false and line.machine.amount>0 then
        local spec=catalog.entities[line.machine.proto.name]
        if spec then machines[spec]=true end
        if line.beacon and (line.beacon.amount or 0)>0 then add_source(line.beacon,key) end
      end
    end
  end
  scan(floor,"floor")
  prepare_surface(surface,machines,margin)
  return function(machine,line,here,tower,recipe,research)
    local readings={}
    local own=by_line[here]
    local function record(a,b)
      return function(v,n)
        n=n or 0
        v.sources={[a.key]=v.count-n}
        if b then v.sources[b.key]=n end
        readings[#readings+1]=v
      end
    end
    local electric=machine.prototype.electric_energy_source_prototype and not machine.prototype.burner_prototype
    local function mixtures(a,start)
      local result={}
      for j=start,#sources do
        local b=sources[j]
        if a~=b and a.plan.proto.name==b.plan.proto.name and a.quality==b.quality then
          result[#result+1]={plan=b.plan,record=record(a,b)}
        end
      end
      return result
    end
    if electric and not line.beacon then
      for j,a in ipairs(sources) do
        local proto=prototypes.entity[a.plan.proto.name]
        if proto and not Snapshot.blocked_property(proto,machine.surface) then
          measure_beacons(tr,machine,a.plan,proto,recipe,research,record(a),mixtures(a,j+1))
        end
      end
    end
    local spec,towers=measure_beacons(tr,machine,line.beacon,tower,recipe,research,nil,
      electric and own and mixtures(own,1) or nil)
    return spec,towers,#readings>0 and readings or nil
  end
end

-- A Planner research recipe is a group of technologies of equal duration
-- accepted by the lab. A pack costing multiple units is part of the key.
local function research_process(tr,line,proto)
  local packs,allowed={},{}
  for _,id in pairs(proto.lab_inputs) do packs[#packs+1]=id;allowed[id]=true end
  table.sort(packs)
  local prefix="impostor-research-"..table.concat(packs,"-").."-"
  local name=line.recipe.proto.name
  local ticks=tonumber(name:sub(#prefix+1):match("^%d+"))
  if name:sub(1,#prefix)~=prefix or not ticks or ticks<=0 then error(tr("研究中心与科技包类别不匹配 ","Lab and science pack categories do not match: ")..name,0) end
  local selected,amounts={},{}
  for _,v in ipairs(line.ingredients or {}) do
    local id=v.proto.name
    if not allowed[id] then error(proto.name..tr(" 不能使用科技包 "," cannot use science pack ")..id,0) end
    selected[id]=true
  end
  for _,tech in pairs(prototypes.get_technology_filtered{{filter="hidden",invert=true}}) do
    if not tech.research_trigger and tech.research_unit_energy==ticks then
      local extra,match={},true
      for _,part in pairs(tech.research_unit_ingredients) do
        if not selected[part.name] then match=false;break end
        if part.amount~=1 then extra[#extra+1]=part.name.."-"..part.amount end
      end
      table.sort(extra)
      local suffix=#extra>0 and "-"..table.concat(extra,"-") or ""
      if match and name==prefix..ticks..suffix then
        for _,part in pairs(tech.research_unit_ingredients) do amounts[part.name]=part.amount end
      end
    end
  end
  local ingredients={}
  for _,id in ipairs(packs) do
    if selected[id] then
      if not amounts[id] then error(tr("没有使用所选科技包和研究周期的科技 ","No technology uses the selected packs and research cycle: ")..id,0) end
      local p=prototypes.item[id]
      local capacity=p.get_durability("normal") or p.science_capacity*prototypes.quality.normal.science_capacity_multiplier
      ingredients[#ingredients+1]={type="item",name=id,amount=amounts[id]*proto.science_pack_drain_rate_percent/(100*capacity)}
    end
  end
  if #ingredients==0 then error(tr("缺少研究所需的科技包","Missing required science packs"),0) end
  return {energy=ticks/60,ingredients=ingredients,products={},service={key="custom-research-"..ticks,amount=1}}
end

-- FP's thermal operations run on real fluid boxes. The unit of work is
-- one unit of incoming fluid. Power is energy per unit multiplied by flow.
local function native_process(tr,line,proto,quality)
  local name=line.recipe.proto.name
  if proto.type=="rocket-silo" and proto.fixed_recipe and name~=proto.fixed_recipe.name then
    local part=proto.fixed_recipe.products[1].name
    local required=proto.rocket_parts_required
    local suffix="-from-"..required.."-"..part
    if name:sub(-#suffix)~=suffix then error(tr("发射井组件与计划不符 ","Incorrect rocket parts for ")..name,0) end
    local launch={energy=1,ingredients={{type="item",name=part,amount=required}},products={}}
    -- FP exposes the occupation of the launcher separately from the
    -- concurrent crafting work. The same physical silos must cover both.
    for _,v in ipairs(line.ingredients) do
      if v.proto.name==part then launch.speed=v.amount/(required*line.machine.amount) end
    end
    if proto.launch_to_space_platforms and name=="impostor-rocket"..suffix then
      launch.service={key="custom-silo-rocket",amount=1}
    else
      local payload=name:sub(1,-#suffix-1):match("^impostor%-launch%-(.+)$")
      local item=payload and prototypes.item[payload]
      local pad=prototypes.entity["cargo-landing-pad"]
      if proto.launch_to_space_platforms or not item or #item.rocket_launch_products==0 or not pad then
        error(tr("无法核对火箭载荷及其地面交付 ","Cannot verify the payload and ground delivery for ")..name,0)
      end
      launch.ingredients[2]={type="item",name=payload,amount=1}
      launch.products=item.rocket_launch_products
      launch.landing={name=pad.name,type=pad.type,size={pad.tile_width,pad.tile_height},grid=pad.build_grid_size,payload=payload}
    end
    return launch
  end
  if proto.type=="container" then
    local key=name:match("^impostor%-spoiling%-(.+)$")
    local item=key and prototypes.item[key]
    local result=item and item.spoil_result
    local ticks=item and item.get_spoil_ticks("normal")
    if not result or not ticks or ticks<=0 or item.spoil_to_trigger_result then
      error(tr("此物料无法在容器中安全转化 ","Unsafe conversion in a container: ")..name,0)
    end
    local slots=proto.get_inventory_size(defines.inventory.chest,quality)
    return {energy=ticks/(60*item.stack_size),speed=slots,ingredients={{type="item",name=key,amount=1}},
      products={{type="item",name=result.name,amount=1}}}
  end
  if proto.type=="lab" and name:match("^impostor%-research%-") then return research_process(tr,line,proto) end
  if proto.type=="boiler" and name:match("^impostor%-boil%-") then
    local input,output
    for _,box in pairs(proto.fluidbox_prototypes) do
      if box.production_type=="output" then output=box.filter
      elseif box.production_type=="input" or box.production_type=="input-output" then input=box.filter end
    end
    local thermal=proto.heat_energy_source_prototype
    if not (input and output and proto.boiler_mode=="output-to-separate-pipe" and (proto.burner_prototype or thermal)) then
      error(tr("锅炉需要独立的进液口、出汽口及燃料或热力接口 ","Boiler needs separate fluid ports and a fuel or heat source: ")..proto.name,0)
    end
    local goal=math.min(proto.target_temperature,output.max_temperature)
    local lo=math.max(proto.minimum_input_temperature or -math.huge,input.default_temperature)
    local hi=math.min(proto.maximum_input_temperature or math.huge,input.max_temperature,goal)
    local t=(line.recipe.temperatures or {})[input.name] or input.default_temperature
    if name~=table.concat({"impostor-boil",input.name,lo,hi,output.name,goal},"-") or t<lo or t>hi or t>=goal then
      error(tr("锅炉的液体或温度与计划不符 ","Boiler fluid or temperature differs from the plan: ")..name,0)
    end
    local heat
    if thermal then
      local socket=thermal.connections and thermal.connections[1]
      if not socket or #thermal.connections~=1 then
        error(tr("换热器需要一个明确的热力接口 ","Expected one heat connection on ")..proto.name,0)
      end
      heat={x=math.floor(proto.tile_width/2+socket.position[1]),y=math.floor(proto.tile_height/2+socket.position[2]),
        direction=socket.direction,minimum=thermal.min_working_temperature,maximum=thermal.max_temperature,
        specific_heat=thermal.specific_heat,gradient=thermal.min_temperature_gradient,transfer=thermal.max_transfer*60}
    end
    return {energy=1,heat=heat,ingredients={{type="fluid",name=input.name,amount=1}},
      products={{type="fluid",name=output.name,amount=input.heat_capacity/output.heat_capacity,temperature=goal}},
      speed=proto.get_max_energy_usage(quality)*60/(input.heat_capacity*(goal-t)),input_temperature=t}
  end
  if proto.type=="generator" and name=="impostor-electricity" then
    local fuel=line.machine.fuel
    local fluid=fuel and prototypes.fluid[fuel.proto.name]
    local t=fuel and fuel.temperature
    if not fluid or proto.burns_fluid or not t or t<=fluid.default_temperature or t>fluid.max_temperature then
      error(tr("发电机需要指定温度的热流体 ","Generator needs hot fluid at the specified temperature: ")..proto.name,0)
    end
    local joules=fluid.heat_capacity*(math.min(t,proto.maximum_temperature)-fluid.default_temperature)*proto.effectivity
    local flow=proto.get_fluid_usage_per_tick(quality)*60
    local watts=proto.get_max_energy_production(quality)*60
    if joules<=0 or flow<=0 or watts<=0 then error(tr("发电机热功率无效 ","Invalid generator heat output: ")..proto.name,0) end
    local power=math.min(watts,flow*joules)
    if proto.scale_fluid_usage then flow=power/joules end
    return {energy=1,ingredients={{type="fluid",name=fluid.name,amount=1}},products={},
      speed=flow,input_temperature=t,service={key="custom-electric-power",amount=power/flow}}
  end
end

-- A direct, guaranteed hostile spawn is different from a spoil product.
-- Unknown or compound expiry actions must remain unsupported.
local function hatch_result(expiry)
  if not expiry or not expiry.items_per_trigger then return end
  local function single(list) return list and #list==1 and list[1] end
  local action=single(expiry.trigger)
  if not action or action.type~="direct" or action.probability~=1 or action.repeat_count~=1 then return end
  local delivery=single(action.action_delivery)
  if not delivery or delivery.type~="instant" or delivery.target_effects then return end
  local effect=single(delivery.source_effects)
  if not effect or effect.type~="create-entity" or not effect.as_enemy or effect.probability~=1
     or effect.repeat_count~=1 or effect.repeat_count_deviation~=0 then return end
  local unit=prototypes.entity[effect.entity_name]
  if unit and unit.type=="unit" then
    return {entity=unit.name,items_per_trigger=expiry.items_per_trigger}
  end
end

local function spoil_quality(item,q)
  local change=item.spoil_quality_change
  for _=1,math.abs(change) do
    local step=change>0 and q.next or nil
    if change<0 then step=q.previous end
    if not step then break end
    q=step
  end
  if item.spoil_quality_max and q.level>item.spoil_quality_max.level then q=item.spoil_quality_max end
  if item.spoil_quality_min and q.level<item.spoil_quality_min.level then q=item.spoil_quality_min end
  return q.name
end

-- A recipe grade can differ from both the installed machine and the
-- grades on individual ports. Keep the actual game projection for each.
local function recipe_modes(grades,recipe,operation,proto,chance,roll_force)
  if #grades<2 or proto.type=="lab" then return end
  local modes={}
  for _,q in ipairs(grades) do
    if q.name=="normal" or proto.type=="container" or (not operation and recipe.can_set_quality) then
      local items,rolls={},{}
      local valid=true
      local function bind(k,name)
        if items[k] and items[k]~=name then valid=false end
        items[k]=name
      end
      for i,v in ipairs(recipe.ingredients) do
        if v.type=="item" then bind(v.name,operation and q.name or recipe.get_ingredient_quality(i,q).name) end
      end
      for i,v in ipairs(recipe.products) do
        if v.type=="item" then
          local grade=operation and q.name or recipe.get_product_quality(i,q).name
          if proto.type=="container" then grade=spoil_quality(prototypes.item[recipe.ingredients[1].name],q) end
          bind(v.name,grade)
          if chance>0 and v.affected_by_quality then rolls[v.name]=prototypes.quality[grade].get_roll_chances(chance,roll_force) end
        end
      end
      if valid and next(items) then modes[q.name]={items=items,rolls=next(rolls) and rolls or nil} end
    end
  end
  return next(modes) and modes or nil
end

-- Capture only for a local acceptance export. Neither planning mod is
-- loaded on the separate evaluation map.
local function bench_environment(force)
  local env={mods={},game_version=script.active_mods.base,map_seed=game.surfaces[1].map_gen_settings.seed,
    force={technologies={},bonuses={}},settings={startup={},global={}}}
  for name,v in pairs(script.active_mods) do
    if name~="factorycc" and name~="factoryplanner" then env.mods[name]=v end
  end
  for name,t in pairs(force.technologies) do
    env.force.technologies[name]={level=t.level,researched=t.researched}
  end
  for _,key in ipairs{"inserter_stack_size_bonus","bulk_inserter_capacity_bonus","belt_stack_size_bonus"} do
    env.force.bonuses[key]=force[key]
  end
  for scope,dest in pairs(env.settings) do
    for name,v in pairs(scope=="startup" and settings.startup or settings.global) do
      if not name:match("^factorycc") and not name:match("^factoryplanner") and not name:match("^fp%-") then
        dest[name]=v.value
      end
    end
  end
  return env
end

function Snapshot.capture(packed, force, tr, preview, benchmark)
  if not packed or not packed.top_floor then error(tr("请先选中并求解 Factory Planner 工厂。","Select and solve a Factory Planner factory first."),0) end
  local catalog=Catalog.start()
  local access=Technology.project(catalog,force,preview)
  storage.task_sequence=(storage.task_sequence or 0)+1
  local token=tostring(game.tick).."-"..force.index.."-"..storage.task_sequence
  local snapshot={schema_version=1,token=token,planner=packed,mods=script.active_mods,recipes={},evaluated={},fluids=catalog.fluids,item_stack_sizes={}}
  snapshot.allow_unresearched=preview
  local surface=game.create_surface("factorio-bus-export-"..token,
    {width=0,height=0,autoplace_controls={},default_enable_all_autoplace_controls=false})
  -- Own the temporary surface before any chunk generation or tile edits can fail.
  local ok,err=pcall(function()
    snapshot.ground_planets={}
    for name in pairs(game.planets) do snapshot.ground_planets[#snapshot.ground_planets+1]=name end
    table.sort(snapshot.ground_planets)
    local measure=fields(tr,packed.top_floor,surface,catalog)
    local grades={}
    for _,name in ipairs(catalog.qualities) do
      if access.qualities[name] then grades[#grades+1]=prototypes.quality[name] end
    end
    if #grades>1 then snapshot.item_qualities={} end
    local function walk(floor,path)
      for index,line in ipairs(floor.lines or {}) do
        local here=path.."/"..(index-1)
        if line.class=="Floor" then walk(line,here)
        elseif line.active~=false and line.machine.amount>0 then
          local name=line.recipe.proto.name
          local quality=line.machine.quality_proto and line.machine.quality_proto.name or "normal"
          if not access.qualities[quality] then
            error(tr("当前阵营尚未解锁设备品质 ","The force has not unlocked the machine quality: ")..quality,0)
          end
          local spec=catalog.entities[line.machine.proto.name]
          local proto=spec and spec.prototype
          if not proto then error(tr("设备原型已失效 ","Machine prototype unavailable: ")..line.machine.proto.name,0) end
          local operation=native_process(tr,line,proto,quality)
          local definition=operation or catalog.recipes[name]
          local recipe=operation or definition and definition.prototype
          if not recipe then error(tr("配方原型已失效：","Recipe prototype unavailable: ")..name,0) end
          local special={}
          local products={}
          for _,p in ipairs(definition.products) do
            if p.probability and p.probability~=1 or not p.amount then special[#special+1]="probability" end
            products[#products+1]=p
          end
          if not operation then
            local u=prototypes.utility_constants
            local refill={multiplier=recipe.overload_multiplier,extra=recipe.allow_inserter_overload,
              factor=u.dynamic_recipe_overload_factor,minimum=u.minimum_recipe_overload_multiplier,
              maximum=u.maximum_recipe_overload_multiplier}
            snapshot.recipes[name]={name=name,energy=definition.energy,ingredients=definition.ingredients,products=products,special_mechanics=special,refill=refill,
              blocked_property=Snapshot.blocked_property(recipe),enabled=access.enabled[name]==true}
          end
          local perishable={}
          local function record_item(id)
            local item=prototypes.item[id]
            snapshot.item_stack_sizes[id]=item.stack_size
            local ticks=item.get_spoil_ticks("normal")
            if snapshot.item_qualities then
              local info=snapshot.item_qualities[id] or {}
              for _,q in ipairs(grades) do
                local v=info[q.name] or {level=q.level}
                if ticks>0 then
                  v.ticks=item.get_spoil_ticks(q)
                  if item.spoil_result then v.result_quality=spoil_quality(item,q) end
                end
                if proto.type=="lab" then v.capacity=item.get_durability(q) or item.science_capacity*q.science_capacity_multiplier end
                info[q.name]=v
              end
              snapshot.item_qualities[id]=info
            end
            if ticks>0 then
              local result=item.spoil_result
              if result then snapshot.item_stack_sizes[result.name]=result.stack_size end
              local expiry=item.spoil_to_trigger_result
              perishable[id]={ticks=ticks,result=result and result.name,result_stack=result and result.stack_size,
                trigger=expiry~=nil,hatch=hatch_result(expiry)}
            end
          end
          for _,list in ipairs{definition.ingredients,definition.products} do
            for _,v in ipairs(list) do if v.type=='item' then record_item(v.name) end end
          end
          local tower
          if line.beacon and line.beacon.amount and line.beacon.amount~=0 then
            tower=prototypes.entity[line.beacon.proto.name]
          end
          local planets=locations(recipe,proto,surface,tower)
          local machine=surface.create_entity{name=proto.name,position={0.5*spec.width,0.5*spec.height},quality=quality,force=force}
          if not machine then error(tr("无法评估计划机器：","Cannot evaluate planned machine: ")..proto.name,0) end
          -- Electric furnaces select the recipe from their input at runtime.
          local lab=proto.type=="lab"
          local passive=operation and not lab
          if operation then
            if passive and tower then error(tr("此设备不接受插件塔 ","This machine rejects beacons: ")..proto.name,0) end
          elseif machine.type~='furnace' then
            machine.set_recipe(name)
            if not machine.get_recipe() then error(tr("计划机器不接受配方：","Planned machine rejects recipe: ")..name,0) end
          else
            local compatible=false
            for _,category in pairs(recipe.categories) do
              if proto.crafting_categories[category] then compatible=true end
            end
            if not compatible then error(tr("计划熔炉不接受配方：","Planned furnace rejects recipe: ")..name,0) end
          end
          local modules=install_modules(tr,machine,line.machine)
          local beacon,towers,exposure=nil,{},nil
          local research=not operation and force.recipes[name].productivity_bonus or 0
          if not passive then beacon,towers,exposure=measure(machine,line,here,tower,recipe,research) end
          local ports={}
          for _,direction in ipairs(operation and {0} or {0,4,8,12}) do
            machine.direction=direction
            capture_ports(machine,ports,recipe,tr)
          end
          local effects=machine.effects or {}; local consumption=effects.consumption or 0
          local peak=proto.type=="container" and 0 or proto.get_max_energy_usage(quality)*60*math.max(0.2,1+consumption)
          local fuel
          local burner=proto.burner_prototype
          if burner then
            local wanted=line.machine.fuel and line.machine.fuel.proto.name
            local function compatible(item)
              if not item then return false end
              for _,category in pairs(item.fuel_categories or {}) do
                if burner.fuel_categories[category] then return true end
              end
              return false
            end
            if not wanted then
              -- An implicit fuel is only well-defined for a unique choice.
              for id,item in pairs(catalog.fuel) do
                if compatible(item) then
                  if wanted then error(tr("请在规划中指定燃料 ","Select a fuel in the plan for ")..proto.name,0) end
                  wanted=id
                end
              end
            end
            local item=catalog.fuel[wanted]
            if not compatible(item) then
              error(tr("设备不接受该燃料 ","Incompatible fuel for ")..proto.name.." / "..(wanted or "?"),0)
            end
            fuel={name=wanted,per_second=peak/(item.fuel_value*burner.effectivity)}
            record_item(wanted)
            local residue=item.burnt_result
            if residue then
              if burner.burnt_inventory_size==0 then
                error(tr("设备没有燃烧残留物槽 ","Missing burnt result inventory on ")..proto.name.." / "..wanted.." → "..residue.name,0)
              end
              fuel.burnt_result=residue.name
              record_item(residue.name)
            end
          end
          local drain=proto.electric_energy_source_prototype and proto.electric_energy_source_prototype.drain*60 or 0
          -- Entity productivity covers the machine and its modules. Research
          -- belongs to the force's recipe. The recipe cap applies to their sum.
          -- Labs already include the force's research productivity in
          -- their live value. Never add it again as a recipe technology.
          local productivity=passive and 0 or machine.productivity_bonus+research
          local speed=passive and operation.speed or working_speed(machine)
          local eject=proto.type=="furnace" and proto.vector_to_place_result
          local silo
          if proto.type=="rocket-silo" then
            local fixed=proto.fixed_recipe
            if not fixed or #fixed.products~=1 or fixed.products[1].type~="item" then
              error(tr("发射井缺少固定的组件配方 ","The silo needs a fixed parts recipe: ")..proto.name,0)
            end
            silo={part=fixed.products[1].name,recipe=fixed.name,required=proto.rocket_parts_required,
              capacity=proto.rocket_parts_storage_cap,platforms=proto.launch_to_space_platforms}
          end
          local chance=math.max(0,effects.quality or 0)
          -- FP's unqualified balance uses the normal recipe as its basis.
          local chances=chance>0 and prototypes.quality.normal.get_roll_chances(chance,access.roll_force) or nil
          local finished=false
          if proto.type=="assembling-machine" or proto.type=="furnace" then
            local behavior=machine.get_or_create_control_behavior()
            finished=behavior~=nil and behavior.circuit_read_recipe_finished~=nil
          end
          snapshot.evaluated[here]={operation=operation,beacon=beacon,exposure=exposure,perishable=perishable,fuel=fuel,crafting_speed=speed,
            productivity_bonus=math.min(productivity,recipe.maximum_productivity or math.huge),research_bonus=research,
            quality_probability=chance,quality_chances=chances,planets=planets,module_slots=proto.module_inventory_size,
            quality_modes=recipe_modes(grades,recipe,operation,proto,chance,access.roll_force),
            module_inventory=lab and defines.inventory.lab_modules or defines.inventory.crafter_modules,
            peak_power_watts=peak,joules_per_craft=peak*recipe.energy/speed,
            prototype={name=proto.name,quality=machine.quality.name,type=spec.type,width=spec.width,height=spec.height,idle_power_watts=drain,
              recipe_finished=finished,circuit_reach=proto.get_max_circuit_wire_distance(quality),
              silo=silo,ejection=eject and {math.floor(proto.tile_width/2+eject[1]),math.floor(proto.tile_height/2+eject[2])} or nil,
              use_mirroring=proto.use_mirroring or nil,fluid_ports=ports,blueprint_modules=modules,electric=proto.electric_energy_source_prototype~=nil}}
          -- Only probe the disposable evaluator, after all effects have been read.
          -- Crafter slots can hold more than a normal stack. The generic
          -- inventory query counts other ingredients' slots too, and insert()
          -- can also fill fuel/module slots. Count only the recipe input.
          if not operation and proto.type=="assembling-machine" then
            local inv=machine.get_inventory(defines.inventory.crafter_input)
            if inv and inv.is_empty() then
              local limits={slots=#inv,items={}}
              for i,v in ipairs(recipe.ingredients) do
                if v.type=="item" then
                  local item={name=v.name,quality=recipe.get_ingredient_quality(i,"normal").name}
                  local size=math.max(prototypes.item[v.name].stack_size,math.ceil(v.amount))
                  local before=0
                  while size<=2147483647 do
                    machine.insert{name=item.name,quality=item.quality,count=size}
                    local n=inv.get_item_count(item)
                    if n==before then
                      if n>0 then limits.items[v.name]=n end
                      break
                    end
                    before=n
                    size=size*2
                  end
                end
              end
              snapshot.evaluated[here].input_inventory=limits
            end
          end
          for _,t in ipairs(towers) do t.destroy() end
          machine.destroy()
        end
      end
    end
    walk(packed.top_floor,"floor")
    snapshot.hardware,snapshot.construction=Catalog.project(catalog,force,access)
    if benchmark then snapshot.hardware.bench_environment=bench_environment(force) end
    local heat,frost=false,false
    for _,v in pairs(packed.top_floor.ingredients or {}) do
      heat=heat or v.proto.name=="custom-heat-power"
      frost=frost or v.proto.name=="custom-heating-power"
    end
    -- The player can select another eligible surface after capture.
    for _,world in pairs(snapshot.hardware.worlds or {}) do
      frost=frost or world.heating
    end
    if heat or frost then
      local loads={}
      if frost then
        for name,e in pairs(catalog.entities) do
          if e.heating>0 then loads[name]=e.heating*60 end
        end
      end
      snapshot.hardware.heat={loads=loads}
    end
  end)
  game.delete_surface(surface)
  if not ok then error(err,0) end
  snapshot.signature=helpers.encode_string(helpers.table_to_json({planner=packed,mods=script.active_mods,recipes=snapshot.recipes,allow_unresearched=preview,
    hardware=snapshot.hardware,evaluated=snapshot.evaluated,item_qualities=snapshot.item_qualities,construction=snapshot.construction}))
  return snapshot
end
return Snapshot
