-- Export processes, not prices. The compiler balances the entire bill together.
-- A craft consumes no *extraction* time. Power is accounted for separately.
local function add(t,key,q)
  if q>0 then t[key]=(t[key] or 0)+q end
end
local function products(rows,bonus)
  local result={}
  for _,p in pairs(rows or {}) do
    local s=p.shared_probability
    local chance=(p.independent_probability or p.probability or 1)*(s and s.max-s.min or 1)
    local amount=p.amount or ((p.amount_min or 0)+(p.amount_max or 0))/2
    local extra=math.max(0,amount-(p.ignored_by_productivity or 0))
    add(result,p.type.."/"..p.name,chance*(amount+bonus*extra))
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
local function recipe_process(r,bonus)
  local inputs,priced={},true
  for _,i in pairs(r.ingredients) do
    -- Temperature-sensitive supply needs its own material balance. Never
    -- treat an arbitrary unit of cold fluid as its hot counterpart.
    if i.minimum_temperature or i.maximum_temperature or i.temperature then priced=false end
    add(inputs,i.type.."/"..i.name,i.amount)
  end
  local outputs=products(r.products,math.min(bonus,r.maximum_productivity or bonus))
  return {inputs=inputs,outputs=outputs,worlds=worlds(r.surface_conditions)},priced and next(inputs)~=nil
end
local function standards()
  local drills={}
  for name,e in pairs(prototypes.entity) do
    if e.type=="mining-drill" and not e.hidden and e.items_to_place_this and e.mining_speed>0 then
      for category in pairs(e.resource_categories or {}) do
        local old=drills[category]
        if not old or e.mining_speed>old.speed or e.mining_speed==old.speed and name<old.name then
          drills[category]={name=name,speed=e.mining_speed}
        end
      end
    end
  end
  return drills
end
local function extract(processes)
  local drills=standards()
  local pump,water=nil,0
  for name,e in pairs(prototypes.entity) do
    if e.type=="offshore-pump" and e.items_to_place_this and not e.hidden then
      local rate=e.get_pumping_speed("normal")
      if rate and rate>0 and (rate>water or rate==water and name<pump.name) then pump,water=e,rate end
    end
  end
  for name,p in pairs(game.planets) do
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
          processes["mine/"..name.."/"..k]={inputs=inputs,outputs=products(m.products,0),
            seconds=m.mining_time/d.speed,device=d.name,worlds={[name]=true}}
        end
      end
    end
    if water and water>0 then
      for k in pairs(auto.tile and auto.tile.settings or {}) do
        local tile=prototypes.tile[k]
        local f=tile and tile.fluid
        if f then
          processes["pump/"..name.."/"..f.name]={inputs={},outputs={["fluid/"..f.name]=1},
            seconds=1/(water*60),device=pump.name,worlds={[name]=true}}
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
  return {placing=placing,processes=processes,unpriced_sources=next(unpriced) and unpriced or nil},locked
end
return Construction
