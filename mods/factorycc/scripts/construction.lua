-- Export processes, not prices. The compiler balances the entire bill together.
-- Supply permissions and economic routes are separate. In particular a
-- hidden disassembly route must never unlock its products in the UI.
local function add(t,key,q)
  if q>0 then t[key]=(t[key] or 0)+q end
end
local function extraction_products(rows)
  local result={}
  for _,p in pairs(rows or {}) do
    local s=p.shared_probability
    local chance=(p.independent_probability or p.probability or 1)*(s and s.max-s.min or 1)
    local amount=p.amount or ((p.amount_min or 0)+(p.amount_max or 0))/2
    add(result,p.type.."/"..p.name,chance*(amount+(p.extra_count_fraction or 0)))
  end
  return result
end
local function worlds(conditions)
  if not conditions or #conditions==0 then return nil end
  local list={}
  for name,p in pairs(game.planets) do
    local ok=true
    for _,c in pairs(conditions) do
      local v=p.prototype.surface_properties[c.property] or prototypes.surface_property[c.property].default_value
      if c.min and v<c.min or c.max and v>c.max then ok=false break end
    end
    if ok then list[name]=true end
  end
  return list
end
local function material(v,q)
  if q and q~="normal" then return "quality/"..q.."/"..v.name end
  return v.type.."/"..v.name
end
local function recipe_process(r,bonus)
  local inputs,priced={},true
  for _,i in pairs(r.ingredients) do
    -- Temperature-sensitive supply needs its own material balance. Never
    -- treat an arbitrary unit of cold fluid as its hot counterpart.
    if i.minimum_temperature or i.maximum_temperature or i.temperature then priced=false end
    add(inputs,i.type.."/"..i.name,i.amount)
  end
  local outputs={}
  for i,p in ipairs(r.products) do
    add(outputs,material(p),r.prototype.get_product_amount(i,math.min(bonus,r.maximum_productivity or bonus)))
  end
  return {inputs=inputs,outputs=outputs,worlds=worlds(r.surface_conditions)},priced and next(inputs)~=nil
end

-- Reference workshop: ordinary machines, with empty slots or a full set
-- of one ordinary productivity/quality module. No beacon or capital cost.
local function workshop(c,supply)
  local machines,modules={},{}
  for name,s in pairs(c.entities) do
    local e=s.prototype
    if not e.hidden and (e.type=="assembling-machine" or e.type=="furnace") then
      for _,stack in pairs(s.placing or {}) do
        if supply[stack.name] then
          for category in pairs(e.crafting_categories) do
            machines[category]=machines[category] or {}
            machines[category][name]=e
          end
          break
        end
      end
    end
  end
  for name,effects in pairs(c.modules) do
    local v=effects.normal
    if v and supply[name] and ((v.productivity or 0)>0 or (v.quality or 0)>0) then modules[name]=v end
  end
  return machines,modules
end
local function accepts(proto,category,effects)
  if proto.allowed_module_categories and not proto.allowed_module_categories[category] then return false end
  local allowed=proto.allowed_effects
  for k,v in pairs(effects) do
    if v~=0 and allowed and not allowed[k] then return false end
  end
  return true
end
local function profiles(r,research,machines,modules)
  local proto=r.prototype
  local options,seen={},{}
  for _,category in pairs(proto.categories) do
    for name,e in pairs(machines[category] or {}) do
      if not seen[name] and (not e.ingredient_count or #r.ingredients<=e.ingredient_count)
          and (not e.fixed_recipe or e.fixed_recipe.name==proto.name) then
        seen[name]=true
        local receiver=e.effect_receiver
        local base=receiver and receiver.base_effect or {}
        local slots=e.module_inventory_size or 0
        local sites=worlds(e.surface_conditions)
        local function offer(effects,module)
          local function effect(k)
            local v=(base[k] or 0)+slots*(effects[k] or 0)
            local range=receiver and receiver[k.."_limits"]
            return range and math.min(range.high,math.max(range.low,v)) or v
          end
          local speed=e.get_crafting_speed("normal")*(1+effect("speed"))
          local prod=math.min(research+effect("productivity"),r.maximum_productivity or math.huge)
          local chance=math.max(0,effect("quality"))
          if speed<=0 or r.energy<=0 then return end
          -- At equal roll probabilities and placement domains, a slower
          -- process with no more output cannot improve the work minimum.
          for i=#options,1,-1 do
            local o=options[i]
            if o.chance==chance and o.sites==sites then
              if o.speed>=speed and o.prod>=prod then return end
              if o.speed<=speed and o.prod<=prod then table.remove(options,i) end
            end
          end
          options[#options+1]={device=name,sites=sites,speed=speed,prod=prod,chance=chance,module=module}
        end
        offer({})
        if slots>0 and receiver and receiver.uses_module_effects then
          for module,effects in pairs(modules) do
            local cat=prototypes.item[module].category
            if accepts(e,cat,effects) and accepts(proto,cat,effects) then offer(effects,module) end
          end
        end
      end
    end
  end
  return options
end
local function project_work(c,force,access,supply)
  local work,rolls,by_chance={},{},{}
  local function roll(chance,grade)
    local id=by_chance[chance]
    if not id then id=#rolls+1 by_chance[chance]=id rolls[id]={} end
    local dist=rolls[id]
    if not dist[grade] then dist[grade]=prototypes.quality[grade].get_roll_chances(chance,access.roll_force) end
    return id
  end
  local machines,modules=workshop(c,supply)
  for name,r in pairs(c.recipes) do
    if access.enabled[name] and next(r.ingredients) and next(r.products) then
      local p=r.prototype
      local valid=true
      for _,v in pairs(r.ingredients) do
        if v.minimum_temperature or v.maximum_temperature or v.temperature then valid=false end
      end
      local options=valid and profiles(r,force.recipes[name].productivity_bonus,machines,modules) or {}
      if next(options) then
        -- Factor the grade x workshop matrix. Quantities depend on
        -- productivity, port identities on grade, roll tables only on effect.
        local grades,variants={},{}
        for _,q in ipairs(c.qualities) do
          if access.qualities[q] and (q=="normal" or p.can_set_quality) then
            local inputs,outputs={},{}
            for i,v in ipairs(r.ingredients) do
              add(inputs,material(v,v.type=="item" and p.get_ingredient_quality(i,q).name),v.amount)
            end
            for i,v in ipairs(r.products) do
              local grade=v.type=="item" and p.get_product_quality(i,q).name
              outputs[i]={key=material(v,grade)}
              if grade and v.affected_by_quality then
                outputs[i].grade=grade
                for _,o in ipairs(options) do
                  if o.chance>0 then o.roll=roll(o.chance,grade) end
                end
              end
            end
            grades[q]={inputs=inputs,outputs=outputs}
          end
        end
        for _,o in ipairs(options) do
          local amounts={}
          for i in ipairs(r.products) do amounts[i]=p.get_product_amount(i,o.prod) end
          variants[#variants+1]={device=o.device,module=o.module,seconds=r.energy/o.speed,worlds=o.sites,
            amounts=amounts,roll=o.roll}
        end
        work[name]={worlds=worlds(r.surface_conditions),grades=grades,variants=variants}
      end
    end
  end
  return {recipes=work,rolls=rolls}
end
-- A global fastest device may be forbidden on the resource's planet.
local function standards()
  local equipment={}
  for name,e in pairs(prototypes.entity) do
    if not e.hidden and e.items_to_place_this and (e.type=="mining-drill" or e.type=="offshore-pump") then
      local sites=worlds(e.surface_conditions)
      local speed=e.type=="mining-drill" and e.mining_speed or e.get_pumping_speed("normal")
      for world in pairs(game.planets) do
        if speed and speed>0 and (not sites or sites[world]) then
          local row=equipment[world] or {drills={}}
          equipment[world]=row
          local function best(old)
            if not old or speed>old.speed or (speed==old.speed and name<old.name) then
              return {name=name,speed=speed}
            end
            return old
          end
          if e.type=="offshore-pump" then row.pump=best(row.pump)
          else
            for category in pairs(e.resource_categories or {}) do row.drills[category]=best(row.drills[category]) end
          end
        end
      end
    end
  end
  return equipment
end
local function extract(processes)
  local equipment=standards()
  for name,p in pairs(game.planets) do
    local fleet=equipment[name] or {drills={}}
    local drills,pump=fleet.drills,fleet.pump
    local gen=p.prototype.map_gen_settings or {}
    local auto=gen.autoplace_settings or {}
    for k in pairs(auto.entity and auto.entity.settings or {}) do
      local e=prototypes.entity[k]
      if e and e.type=="resource" then
        local d=drills[e.resource_category]
        local m=e.mineable_properties
        if d and m.minable and m.mining_time>0 and m.products then
          local inputs={}
          -- The drill charges one fluid_amount per batch of ten operations.
          if m.required_fluid then add(inputs,"fluid/"..m.required_fluid,m.fluid_amount/10) end
          processes["mine/"..name.."/"..k]={inputs=inputs,outputs=extraction_products(m.products),
            seconds=m.mining_time/d.speed,device=d.name,worlds={[name]=true}}
        end
      end
    end
    if pump then
      for k in pairs(auto.tile and auto.tile.settings or {}) do
        local tile=prototypes.tile[k]
        local f=tile and tile.fluid
        if f then
          processes["pump/"..name.."/"..f.name]={inputs={},outputs={["fluid/"..f.name]=1},
            seconds=1/(pump.speed*60),device=pump.name,worlds={[name]=true}}
        end
      end
    end
  end
end
local Construction={}
Construction.worlds=worlds
function Construction.scan(c)
  local placing,processes={},{}
  for name,spec in pairs(c.entities) do
    local e=spec.prototype
    for _,item in pairs(spec.placing or {}) do
      if not placing[name] or item.name==name then placing[name]={name=item.name,count=item.count} end
    end
    if placing[name] and (e.type=="arithmetic-combinator" or e.type=="decider-combinator") and e.electric_energy_source_prototype then
      placing[name].watts=(e.get_max_energy_usage("normal")+e.electric_energy_source_prototype.drain)*60
    end
  end
  extract(processes)
  return {placing=placing,extraction=processes}
end
function Construction.project(c,force,access)
  local processes,unpriced,supply={},{},{}
  local function record(key,p,priced)
    if not next(p.outputs) or (p.worlds and not next(p.worlds)) then return end
    if priced then processes[key]=p end
    for k,q in pairs(p.outputs) do
      -- A returned catalyst is not an acquisition route. Free crafts and
      -- temperature-sensitive recipes can supply equipment without a price.
      if k:sub(1,5)=="item/" and q>(p.inputs[k] or 0) then
        supply[k:sub(6)]=true
        if not priced then unpriced[k]=true end
      end
    end
  end
  for key,v in pairs(c.construction.extraction) do record(key,v,true) end
  for name,r in pairs(c.recipes) do
    if not r.hidden then
      if access.enabled[name] then
        record("craft/"..name,recipe_process(r,force.recipes[name].productivity_bonus))
      elseif access.enabled[name]==false then
        for _,p in pairs(r.products) do
          if p.type=="item" and supply[p.name]==nil then supply[p.name]=false end
        end
      end
    end
  end
  -- Select a placing item per force without modifying the shared prototypes.
  -- A missing route (nil) is distinct from a known locked recipe (false).
  local placing,locked={},{}
  for name,e in pairs(c.entities) do
    local item=c.construction.placing[name]
    for _,stack in pairs(e.placing or {}) do
      if supply[stack.name] then
        locked[name]=nil
        if not item or not supply[item.name] then
          item={name=stack.name,count=stack.count,watts=item and item.watts}
        end
        break
      elseif supply[stack.name]==false then locked[name]=true end
    end
    placing[name]=item
  end
  return {placing=placing,processes=processes,work=project_work(c,force,access,supply),
    unpriced_sources=next(unpriced) and unpriced or nil},locked
end
return Construction
