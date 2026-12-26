-- Loaded through Factory Planner's test hook only during fixture creation.
local Factory=require("__factoryplanner__.backend.data.Factory")
local FactoryItem=require("__factoryplanner__.backend.data.FactoryItem")
local Line=require("__factoryplanner__.backend.data.Line")
local find=prototyper.util.find

local function solve(name,case)
  local player=game.get_player(1)
  local factory=Factory.init(name,"simplex")
  local district=lib.context.get(player,"District")
  district:insert(factory)
  lib.context.set(player,factory)
  for item,rate in pairs(case.targets) do
    local kind=prototypes.fluid[item] and "fluid" or "item"
    local product=FactoryItem.init(assert(find("items",item,kind),item))
    product.definition={type="amount",amount=rate}
    factory:insert(product)
  end
  for _,spec in ipairs(case.lines) do
    local recipe=assert(find("recipes",spec[1]),spec[1])
    local line=Line.init(recipe)
    local machine=assert(find("machines",spec[2] or "assembling-machine-2",recipe.combined_category),spec[1])
    line:change_machine_to_proto(player,machine)
    factory.top_floor:insert(line)
    line.recipe:apply_temperature_defaults(player,nil)
    for _,v in ipairs(recipe.ingredients) do
      if v.type=="fluid" then line.recipe:set_temperature(v.name,prototypes.fluid[v.name].default_temperature) end
    end
    line.machine:summarize_effects()
  end
  solver.update(player,factory)
  local packed=factory:pack(true)
  for _,line in ipairs(packed.top_floor.lines) do
    assert(line.machine.amount>0,"unsolved line in "..name)
  end
  return packed
end

remote.add_interface("bench-plans",{solve=solve})
return function() end
