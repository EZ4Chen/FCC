-- Exercise the Mod's static scan and per-force projection without a save.
package.path="mods/factorycc/?.lua;"..package.path
local Hardware=dofile("mods/factorycc/scripts/hardware.lua")
local Technology=require("scripts.technology")
local Catalog=require("scripts.catalog")
local function one() return 1 end
local arm={
  has_flag=function() return false end,
  name="test-arm",type="inserter",tile_width=1,tile_height=1,items_to_place_this={},
  electric_energy_source_prototype={drain=1},inserter_stack_size_bonus=1,
  inserter_pickup_position={x=0,y=-4},inserter_drop_position={x=0,y=4.2},
  allow_custom_vectors=true,uses_inserter_stack_size_bonus=true,
  get_max_circuit_wire_distance=one,get_max_energy_usage=one,
  get_inserter_rotation_speed=one,get_inserter_extension_speed=one
}
local c={entities={[arm.name]={prototype=arm}},modules={},recipes={},qualities={"normal"},construction={extraction={},placing={}}}
local force={recipes={},technologies={},belt_stack_size_bonus=0,inserter_stack_size_bonus=2}
script={active_mods={}}
c.hardware=Hardware.scan(c)
local function project() return Catalog.project(c,force,Technology.project(c,force,false)).items[arm.name] end
local fixed=project()
assert(fixed.pickup[2]==-4 and fixed.drop[2]==4.2 and fixed.hand==4)
assert(fixed.vectors==nil,"custom vectors alone must not unlock positions")
script.active_mods.bobinserters="3.0.0"
assert(project().vectors==nil,"fixed four-tile reach does not permit adjusted points")
force.technologies["bob-long-inserters-2"]={researched=true}
local partial=project().vectors
assert(#partial.rings==2 and partial.rings[1]==1 and partial.rings[2]==3 and not partial.offset)
force.technologies["bob-long-inserters-2"].researched=false
assert(project().vectors==nil,"stale force research")
arm.allow_custom_vectors=false
assert(project().vectors==nil,"prototype denied custom positions")

-- A preview is local to the capturing player. Only real unlock effects
-- count, and the actual capacity and productivity bonuses still apply.
data={extend=function(_,rows)
  assert(#rows==2)
  local settings={}
  for _,row in ipairs(rows) do
    assert(row.setting_type=="runtime-per-user")
    settings[row.name]=row
  end
  local tech=settings[Technology.setting]
  assert(tech.type=="bool-setting" and tech.default_value==false)
  local port=settings["factorycc-backend-port"]
  assert(port.type=="int-setting" and port.default_value==18433 and port.minimum_value==1 and port.maximum_value==65535)
end}
dofile("mods/factorycc/settings.lua")
prototypes={quality={rare={level=2}}}
c.qualities={"normal","rare"}
c.entities[arm.name].placing={{name="arm-item",count=1}}
c.hardware=Hardware.scan(c)
c.construction={extraction={},placing={}}
force.is_quality_unlocked=function() return false end
force.technologies.upgrade={enabled=true,researched=false,prototype={effects={
  {type="unlock-recipe",recipe="make-arm"},{type="unlock-recipe",recipe="hidden"}}}}
for _,id in ipairs{"make-arm","hidden","disabled"} do
  c.recipes[id]={prototype={categories={},get_product_amount=function(_,p) return 1+p end},hidden=id=="hidden",ingredients={{type="item",name="plate",amount=1}},
    products={{type="item",name=id=="make-arm" and "arm-item" or id,amount=1}}}
  force.recipes[id]={enabled=false,productivity_bonus=0.1}
end
local function check(preview)
  local player={mod_settings={[Technology.setting]={value=preview}}}
  local access=Technology.project(c,force,Technology.preview(player))
  assert(access.enabled["make-arm"]==preview and not access.enabled.hidden and not access.enabled.disabled)
  assert((access.roll_force==force)==not preview)
  local hw,cost=Catalog.project(c,force,access)
  local item=hw.items[arm.name]
  assert((not hw.locked[arm.name])==preview and (not item.locked)==preview)
  assert((item.qualities and item.qualities.rare~=nil or false)==preview)
  assert(item.hand==4 and hw.belt_stack_limit==1)
  local process=cost.processes["craft/make-arm"]
  assert((process~=nil)==preview)
  if process then assert(process.outputs["item/arm-item"]==1.1) end
  assert(not force.recipes["make-arm"].enabled and not force.technologies.upgrade.researched)
end
check(false)
check(true)
check(false)

-- A capability belongs to the provider, not every entity of its type.
game={planets={home={prototype={surface_properties={pressure=1}}},
               other={prototype={surface_properties={pressure=2}}}}}
prototypes.mod_data={["factorycc-constant-signals"]={data={custom=true}}}
local signal={}
for _,name in ipairs{"custom","clock","hidden"} do
  signal[name]={prototype={name=name,type="constant-combinator",tile_width=1,tile_height=1,
    items_to_place_this={{name=name,count=1}},get_max_circuit_wire_distance=one,
    has_flag=function(flag) return name=="hidden" and flag=="not-blueprintable" end,
    surface_conditions={{property="pressure",min=2}}}}
end
local devices=Hardware.scan{entities=signal,qualities={"normal"}}.items
assert(devices.custom.constant_signals and not devices.clock.constant_signals and not devices.hidden)
assert(devices.custom.worlds.other and not devices.custom.worlds.home)

-- An unpriced recipe and an extraction route are both legitimate sources.
c.recipes.free={prototype={get_product_amount=one},ingredients={},products={{type="item",name="alternate",amount=1}}}
force.recipes.free={enabled=true,productivity_bonus=0}
c.entities[arm.name].placing[2]={name="alternate",count=2}
c.construction.placing[arm.name]={name="arm-item",count=1}
local function alternate()
  local hw,cost=Catalog.project(c,force,Technology.project(c,force,false))
  assert(not hw.items[arm.name].locked and cost.placing[arm.name].name=="alternate")
  assert(cost.placing[arm.name].count==2 and c.construction.placing[arm.name].name=="arm-item")
  return cost
end
assert(alternate().unpriced_sources["item/alternate"])
force.recipes.free.enabled=false
c.construction.extraction["mine/other/alternate"]={inputs={},outputs={["item/alternate"]=1}}
assert(not alternate().unpriced_sources)

-- Changing the target in the game must update both the offered equipment
-- and the settings sent with the compile request.
local F=require("scripts.form").en
local function profile(belt)
  local p={options={},defaults={},rejected={}}
  for _,k in ipairs{"belts","arms","poles","buffers","pumps","chests","pipes","buried_pipes","tanks"} do
    local name=k=="belts" and belt or k
    p.options[k]={{name=name}}
    p.defaults[k]={name}
  end
  return p
end
local home,other=profile("home-belt"),profile("other-belt")
other.worlds={"other"}
storage={}
local form={device_profiles={other},settings={planet="home",allowed_devices={},limit=1,
  optimization={mode="auto",auto_limit=true,auto_workers=true,seed=0}}}
local ctx={index=1,home_devices=home,form=form,grades={},layers={},stacks={},limits={},freshness={},rules={}}
for _,planet in ipairs{"other","home"} do
  F.change(ctx,{tags={cc="setting",key="planet",values={planet}},selected_index=1})
  local settings=F.settings(ctx)
  assert(settings.planet==planet and settings.allowed_devices.belts[1]==planet.."-belt")
end


-- Project an enabled hidden return process without treating it as a
-- placement permission. Use the API's fractional yield and actual grades.
local function grade(_,q) return {name=q} end
local setup={
  type="furnace",crafting_categories={salvage=true},module_inventory_size=2,
  effect_receiver={uses_module_effects=true,base_effect={productivity=0.1}},
  get_crafting_speed=function() return 2 end
}
local scrap={
  prototype={categories={"salvage"},can_set_quality=true,
    get_ingredient_quality=grade,get_product_quality=grade,
    get_product_amount=function(_,bonus) return 0.3*(1+bonus) end},
  hidden=true,energy=3,maximum_productivity=0.25,
  ingredients={{type="item",name="shell",amount=1}},
  products={{type="item",name="dust",amount=0,affected_by_quality=true}}
}
prototypes.item={lens={category="optics"}}
prototypes.quality.normal={get_roll_chances=function(q,f)
  assert(f==force and q==0.08)
  return {normal=1-q,rare=q}
end}
prototypes.quality.rare.get_roll_chances=function() return {rare=1} end
local catalog={
  entities={mill={prototype=setup,placing={{name="mill"}}}},
  qualities={"normal","rare"},modules={lens={normal={quality=0.04,speed=-0.125}}},
  recipes={salvage=scrap},construction={placing={},extraction={
    source={inputs={},outputs={["item/mill"]=1,["item/lens"]=1}}}}
}
force.recipes.salvage={enabled=true,productivity_bonus=0.2}
local quote=require("scripts.construction").project(catalog,force,
  {qualities={normal=true,rare=true},enabled={salvage=true},roll_force=force})
local r=quote.work.recipes.salvage
assert(quote.processes["craft/salvage"]==nil and r.grades.rare.inputs["quality/rare/shell"]==1)
assert(#r.variants==2 and r.variants[1].seconds==1.5 and r.variants[2].seconds==2)
assert(r.variants[2].amounts[1]==0.375 and quote.work.rolls[r.variants[2].roll].normal.rare==0.08)
