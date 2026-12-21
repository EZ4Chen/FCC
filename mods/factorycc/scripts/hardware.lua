local pipeline=require("scripts.pipeline")
local Hardware={}
function Hardware.scan(c)
  local items,reach={}, {}
  local function loc(v) return {v.x or v[1],v.y or v[2]} end
  local qualities=c.qualities
  -- Each variant carries measured values, not a vanilla quality multiplier.
  local function put(p,kind,d,measure)
    d.kind=kind
    d.size={p.tile_width,p.tile_height}
    if measure then
      for k,v in pairs(measure("normal")) do d[k]=v end
      if #qualities>1 then
        d.qualities={}
        for i=2,#qualities do
          local q=qualities[i]
          local value=measure(q)
          value.quality_level=prototypes.quality[q].level
          d.qualities[q]=value
        end
      end
    end
    items[p.name]=d
  end
  local function container(p)
    return function(q) return {slots=p.get_inventory_size(defines.inventory.chest,q),wire=p.get_max_circuit_wire_distance(q)} end
  end
  local function intersect(groups,v)
    local next_groups={}
    for _,category in ipairs(v.connection_category) do
      if not groups then next_groups[#next_groups+1]=category
      else
        for _,was in ipairs(groups) do
          if was==category then next_groups[#next_groups+1]=category break end
        end
      end
    end
    table.sort(next_groups)
    return next_groups
  end
  for name,e in pairs(c.entities) do
    local p=e.prototype
    local k=p.type
    if k=='assembling-machine' or k=='furnace' or k=='electric-pole' or k=='rocket-silo' then
      local length=p.get_max_circuit_wire_distance('normal')
      if length and length>0 then reach[name]=length end
    end
    if k=='loader' or k=='loader-1x1' then
      if (k=='loader' or (p.items_to_place_this and not p.hidden))
          and not p.burner_prototype and not p.fluid_energy_source_prototype and not p.heat_energy_source_prototype
          and (p.loader_adjustable_belt_stack_size or p.loader_max_belt_stack_size<=1) then
        put(p,'loader',{speed=p.belt_speed*480})
      end
    elseif p.items_to_place_this and not p.hidden then
      if k=='container' and p.get_inventory_size(defines.inventory.chest,'normal') then
        put(p,'startup-box',{},container(p))
      elseif k=='logistic-container' and p.logistic_mode=='requester' then
        put(p,'requester',{},container(p))
      elseif k=='logistic-robot' then
        put(p,k,{})
      elseif k=='roboport' and p.electric_energy_source_prototype then
        put(p,'roboport',{radius=p.logistic_radius,robots=p.get_inventory_size(defines.inventory.roboport_robot,'normal'),
          watts=p.get_max_energy_usage('normal')*60+p.electric_energy_source_prototype.drain*60})
      elseif k=='pump' and p.electric_energy_source_prototype then
        local inputs,outputs
        for _,box in pairs(p.fluidbox_prototypes) do
          for _,v in ipairs(box.pipe_connections) do
            if v.connection_type=='normal' and v.flow_direction=='input' then inputs=intersect(inputs,v) end
            if v.connection_type=='normal' and v.flow_direction=='output' then outputs=intersect(outputs,v) end
          end
        end
        if inputs and outputs then
          put(p,'startup-pump',{inputs=inputs,outputs=outputs},function(q)
            return {wire=p.get_max_circuit_wire_distance(q),per_tick=p.get_pumping_speed(q),
              watts=p.get_max_energy_usage(q)*60+p.electric_energy_source_prototype.drain*60}
          end)
        end
      elseif k=='decider-combinator' or k=='arithmetic-combinator' or k=='constant-combinator' then
        local source=p.electric_energy_source_prototype
        put(p,k,{wire=p.get_max_circuit_wire_distance('normal'),
          watts=source and (p.get_max_energy_usage('normal')+source.drain)*60 or 0})
      elseif k=='lightning-attractor' then
        put(p,k,{},function(q) return {radius=p.get_attraction_range_elongation(q)} end)
      elseif k=='heat-pipe' and p.heat_buffer_prototype then
        local core=p.heat_buffer_prototype
        local ports={}
        for _,v in pairs(core.connections) do ports[v.direction]=true end
        if ports[0] and ports[4] and ports[8] and ports[12] then
          put(p,k,{capacity=core.max_transfer*60,maximum=core.max_temperature,
            gradient=core.min_temperature_gradient,radius=p.heating_radius or 0})
        end
      elseif k=='transport-belt' then
        local underground=p.related_underground_belt
        put(p,'belt',{speed=p.belt_speed*480,tunnel=underground and underground.name,
                      wire=p.get_max_circuit_wire_distance('normal')})
      elseif k=='splitter' then
        put(p,'splitter',{speed=p.belt_speed*480})
      elseif k=='underground-belt' then
        put(p,'tunnel',{speed=p.belt_speed*480,span=p.max_underground_distance})
      elseif k=='inserter' and p.electric_energy_source_prototype then
        put(p,'arm',{pickup=loc(p.inserter_pickup_position),drop=loc(p.inserter_drop_position),
          bulk=p.bulk,hand=1+p.inserter_stack_size_bonus,
          full=p.wait_for_full_hand,filters=p.filter_count or 0,
          belt_stack=p.inserter_max_belt_stack_size,match_stack=p.grab_less_to_match_belt_stack,
          idle_watts=p.electric_energy_source_prototype.drain*60},function(q)
            return {rotation=p.get_inserter_rotation_speed(q),extension=p.get_inserter_extension_speed(q),
              wire=p.get_max_circuit_wire_distance(q),watts=p.get_max_energy_usage(q)*60+p.electric_energy_source_prototype.drain*60}
          end)
      elseif k=='electric-pole' then
        put(p,'pole',{connections=p.auto_connect_up_to_n_wires},function(q)
          return {radius=p.get_supply_area_distance(q),wire=p.get_max_wire_distance(q),circuit=p.get_max_circuit_wire_distance(q)}
        end)
      elseif k=='logistic-container' and p.logistic_mode=='passive-provider' then
        put(p,'chest',{},container(p))
      elseif k=='storage-tank' and #p.fluidbox_prototypes==1 then
        local box=p.fluidbox_prototypes[1]
        local ports={}
        local categories
        local supported=not box.filter
        for _,v in ipairs(box.pipe_connections) do
          categories=intersect(categories,v)
          if v.flow_direction~='input-output' or v.connection_type~='normal' then supported=false end
          ports[#ports+1]={v.positions[1].x,v.positions[1].y,v.direction}
        end
        if supported and categories and #categories>0 then
          put(p,'tank',{ports=ports,categories=categories,pipeline=pipeline(p,box.index)},function(q)
            return {wire=p.get_max_circuit_wire_distance(q),volume=box.get_volume(q)}
          end)
        end
      elseif k=='pipe' or k=='pipe-to-ground' then
        local links={}
        local categories
        for _,box in pairs(p.fluidbox_prototypes) do
          for _,v in ipairs(box.pipe_connections) do
            if v.flow_direction=='input-output' and v.positions[1].x==0 and v.positions[1].y==0 then
              links[tostring(v.direction)]=v.connection_type
              if v.connection_type=='normal' then categories=intersect(categories,v) end
            end
          end
        end
        put(p,k,{span=p.max_underground_distance,links=links,categories=categories,pipeline=pipeline(p,1)})
      end
    end
  end
  return {items=items,reach=reach}
end

-- Bob exposes technology permissions separately from the prototype's
-- fixed stroke. Translate those permissions here, before projection.
local function bob_vectors(force,p)
  local v=p.inserter_pickup_position
  local span=math.abs(v.y or v[2])
  local function known(id)
    local tech=force.technologies[id]
    return tech and tech.researched or false
  end
  local long,extended=known('bob-long-inserters-1'),known('bob-long-inserters-2')
  local rings={}
  if span==1 or long or extended then rings[#rings+1]=1 end
  if span==2 or long then rings[#rings+1]=2 end
  if span==3 or extended then rings[#rings+1]=3 end
  if #rings==0 then return end
  return {rings=rings,
    diagonal=known('bob-more-inserters-1'),free=known('bob-more-inserters-2'),offset=known('bob-near-inserters')}
end

function Hardware.project(c,force)
  local known,available,locked={}, {}, {}
  for id,r in pairs(c.recipes) do
    local live=force.recipes[id]
    if live and not r.hidden then
      for _,product in pairs(r.products) do
        if product.type=="item" then
          known[product.name]=true
          if live.enabled then available[product.name]=true end
        end
      end
    end
  end
  for name,e in pairs(c.entities) do
    for _,stack in pairs(e.placing or {}) do
      if available[stack.name] then locked[name]=nil break end
      if known[stack.name] then locked[name]=true end
    end
  end
  local items,marker={},false
  local grades={}
  for i=2,#c.qualities do
    local q=c.qualities[i]
    if force.is_quality_unlocked(q) then grades[#grades+1]=q end
  end
  for name,base in pairs(c.hardware.items) do
    local v={}
    for k,value in pairs(base) do if k~="qualities" then v[k]=value end end
    if locked[name] then v.locked=true
    elseif base.qualities and #grades>0 then
      v.qualities={}
      for _,q in ipairs(grades) do v.qualities[q]=base.qualities[q] end
    end
    if v.kind=="arm" then
      local p=c.entities[name].prototype
      if p.uses_inserter_stack_size_bonus then
        v.hand=v.hand+(p.bulk and force.bulk_inserter_capacity_bonus or force.inserter_stack_size_bonus)
      end
      -- Being writable alone grants no adjustable positions.
      if p.allow_custom_vectors and script.active_mods.bobinserters then v.vectors=bob_vectors(force,p) end
    elseif v.kind=="constant-combinator" and not v.locked and v.size[1]==1 and v.size[2]==1 then marker=true end
    items[name]=v
  end
  for _,v in pairs(items) do
    if v.kind=="belt" then v.open_inlet=not marker or not v.tunnel or locked[v.tunnel] end
  end
  return {schema='factorycc.hardware.v1',mods=script.active_mods,items=items,circuit_reach=c.hardware.reach,
    home=c.home,worlds=c.worlds,belt_stack_limit=1+force.belt_stack_size_bonus,locked=locked}
end
return Hardware
