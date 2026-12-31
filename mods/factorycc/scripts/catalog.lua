-- Static facts belong to this running game, never to the save or a player.
-- Force research, recipes enabled by scripts and measured machine effects
-- are deliberately applied when projecting a plan.
local Hardware=require("scripts.hardware")
local Construction=require("scripts.construction")
local Catalog={}
local active

function Catalog.clear() active=nil end

function Catalog.start()
  if active then return active end
  local c={recipes={},entities={},modules={},qualities={},fluids={},worlds={},fuel={}}
  for name,q in pairs(prototypes.quality) do
    if name=="normal" or (q.level>0 and not q.hidden) then c.qualities[#c.qualities+1]=name end
  end
  table.sort(c.qualities,function(a,b)
    local x,y=prototypes.quality[a].level,prototypes.quality[b].level
    return x<y or x==y and a<b
  end)
  for name,p in pairs(prototypes.recipe) do
    c.recipes[name]={prototype=p,energy=p.energy,ingredients=p.ingredients,products=p.products,
      hidden=p.hidden,maximum_productivity=p.maximum_productivity,surface_conditions=p.surface_conditions}
  end
  for name,p in pairs(prototypes.entity) do
    c.entities[name]={prototype=p,type=p.type,width=p.tile_width,height=p.tile_height,
      placing=p.items_to_place_this,heating=p.heating_energy}
  end
  for name,p in pairs(prototypes.item) do
    if p.type=="module" then
      local effects={}
      for _,q in ipairs(c.qualities) do effects[q]=p.get_module_effects(q) end
      c.modules[name]=effects
    end
    if p.fuel_value>0 then c.fuel[name]=p end
  end
  for name,p in pairs(prototypes.fluid) do
    c.fluids[name]={default_temperature=p.default_temperature,max_temperature=p.max_temperature}
  end
  local surface=game.surfaces[1]
  c.home=surface and surface.planet and surface.planet.name
  local storms=prototypes.mod_data["factorycc-worlds"].data
  for name,p in pairs(game.planets) do
    c.worlds[name]={heating=p.prototype.entities_require_heating,lightning=storms[name],
      freezing=p.prototype.entities_require_heating and prototypes.utility_constants.freezing_temperature or nil}
  end
  c.hardware=Hardware.scan(c)
  c.construction=Construction.scan(c)
  active=c
  return c
end

function Catalog.project(c,force,access)
  local construction,locked=Construction.project(c,force,access)
  return Hardware.project(c,force,access,locked),construction
end
return Catalog
