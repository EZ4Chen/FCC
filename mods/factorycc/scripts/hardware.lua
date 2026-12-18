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
  local function put(p,kind,d)
    d.kind=kind
    d.size={p.tile_width,p.tile_height}
    items[p.name]=d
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
      if (name=='wooden-chest' and k=='container') or (name=='requester-chest' and k=='logistic-container' and p.logistic_mode=='requester') then
        put(p,'startup-box',{slots=p.get_inventory_size(defines.inventory.chest,'normal'),wire=p.get_max_circuit_wire_distance('normal')})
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
          put(p,'startup-pump',{inputs=inputs,outputs=outputs,wire=p.get_max_circuit_wire_distance('normal'),
            per_tick=p.get_pumping_speed('normal'),
            watts=p.get_max_energy_usage('normal')*60+p.electric_energy_source_prototype.drain*60})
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
          rotation=p.get_inserter_rotation_speed('normal'),extension=p.get_inserter_extension_speed('normal'),
          bulk=p.bulk,hand=1+p.inserter_stack_size_bonus+(p.uses_inserter_stack_size_bonus and research or 0),
          full=p.wait_for_full_hand,vectors=vectors(p),filters=p.filter_count or 0,wire=p.get_max_circuit_wire_distance('normal'),
          idle_watts=p.electric_energy_source_prototype.drain*60,
          watts=p.get_max_energy_usage('normal')*60+p.electric_energy_source_prototype.drain*60})
      elseif k=='electric-pole' then
        put(p,'pole',{radius=p.get_supply_area_distance('normal'),wire=p.get_max_wire_distance('normal'),
          connections=p.auto_connect_up_to_n_wires})
      elseif k=='logistic-container' and p.logistic_mode=='passive-provider' then
        put(p,'chest',{slots=p.get_inventory_size(defines.inventory.chest,'normal')})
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
          put(p,'tank',{wire=p.get_max_circuit_wire_distance('normal'),volume=box.get_volume('normal'),ports=ports,categories=categories})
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
  return {schema='factorycc.hardware.v1',mods=script.active_mods,items=items,circuit_reach=reach,locked=locked}
end
return capture
