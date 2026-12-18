local function capture(force)
  local items,reach={},{}
  local known_items,available={},{}
  for _,r in pairs(force.recipes) do
    if not r.prototype.hidden then
      for _,product in pairs(r.products) do
        if product.type=="item" then
          known_items[product.name]=true
          if r.enabled then available[product.name]=true end
        end
      end
    end
  end
  local locked={}
  local function check_unlock(p)
    local known=false
    for _,stack in pairs(p.items_to_place_this or {}) do
      if available[stack.name] then return end
      known=known or known_items[stack.name]
    end
    if known then locked[p.name]=true end
  end
  local function known(id)
    local t=force.technologies[id]
    return t and t.researched or false
  end
  local function vectors(p)
    if not script.active_mods.bobinserters or not p.allow_custom_vectors then return end
    local v=p.inserter_pickup_position
    local span=math.abs(v.y or v[2])
    local long=known('bob-long-inserters-1')
    local extended=known('bob-long-inserters-2')
    return {short=span==1 or long or extended,long=span==2 or long,extended=span==3 or extended,
      diagonal=known('bob-more-inserters-1'),free=known('bob-more-inserters-2'),offset=known('bob-near-inserters')}
  end
  local function loc(v) return {v.x or v[1],v.y or v[2]} end
  local qualities={}
  for name,q in pairs(prototypes.quality) do
    if q.level>0 and not q.hidden and force.is_quality_unlocked(name) then qualities[#qualities+1]=name end
  end
  table.sort(qualities)
  -- Each variant carries measured values, not a vanilla quality multiplier.
  local function put(p,kind,d,measure)
    d.kind=kind
    d.size={p.tile_width,p.tile_height}
    if measure then
      for k,v in pairs(measure("normal")) do d[k]=v end
      if not locked[p.name] and #qualities>0 then
        d.qualities={}
        for _,q in ipairs(qualities) do d.qualities[q]=measure(q) end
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
  for name,p in pairs(prototypes.entity) do
    check_unlock(p)
    local k=p.type
    if k=='assembling-machine' or k=='furnace' or k=='electric-pole' then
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
      if k=='container' and p.tile_width==1 and p.tile_height==1 and p.get_inventory_size(defines.inventory.chest,'normal') then
        put(p,'startup-box',{},container(p))
      elseif name=='requester-chest' and k=='logistic-container' and p.logistic_mode=='requester' then
        put(p,'startup-box',{},container(p))
      elseif name=='roboport' and k=='roboport' and p.electric_energy_source_prototype and prototypes.item['logistic-robot'] then
        put(p,'roboport',{radius=p.logistic_radius,robots=p.get_inventory_size(defines.inventory.roboport_robot,'normal'),
          watts=p.get_max_energy_usage('normal')*60+p.electric_energy_source_prototype.drain*60})
      elseif name=='pump' and k=='pump' and p.electric_energy_source_prototype then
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
      elseif name=='decider-combinator' and k=='decider-combinator' then
        put(p,'startup-control',{wire=p.get_max_circuit_wire_distance('normal')})
      elseif k=='transport-belt' then
        local underground=p.related_underground_belt
        put(p,'belt',{speed=p.belt_speed*480,tunnel=underground and underground.name,
                      wire=p.get_max_circuit_wire_distance('normal')})
      elseif k=='splitter' then
        put(p,'splitter',{speed=p.belt_speed*480})
      elseif k=='underground-belt' then
        put(p,'tunnel',{speed=p.belt_speed*480,span=p.max_underground_distance})
      elseif k=='inserter' and p.electric_energy_source_prototype then
        local research=p.bulk and force.bulk_inserter_capacity_bonus or force.inserter_stack_size_bonus
        put(p,'arm',{pickup=loc(p.inserter_pickup_position),drop=loc(p.inserter_drop_position),
          bulk=p.bulk,hand=1+p.inserter_stack_size_bonus+(p.uses_inserter_stack_size_bonus and research or 0),
          full=p.wait_for_full_hand,vectors=vectors(p),filters=p.filter_count or 0,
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
          put(p,'tank',{ports=ports,categories=categories},function(q)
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
        put(p,k,{span=p.max_underground_distance,links=links,categories=categories})
      end
    end
  end
  for name,v in pairs(items) do
    if locked[name] then v.locked=true end
    if v.kind=="belt" then v.open_inlet=locked["constant-combinator"] or locked[v.tunnel] end
  end
  return {schema='factorycc.hardware.v1',mods=script.active_mods,items=items,circuit_reach=reach,
    belt_stack_limit=1+force.belt_stack_size_bonus,locked=locked}
end
return capture
