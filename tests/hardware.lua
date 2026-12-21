-- Exercise the Mod's static scan and per-force projection without a save.
package.path="mods/factorycc/?.lua;"..package.path
local Hardware=dofile("mods/factorycc/scripts/hardware.lua")
local function one() return 1 end
local arm={
  name="test-arm",type="inserter",tile_width=1,tile_height=1,items_to_place_this={},
  electric_energy_source_prototype={drain=1},inserter_stack_size_bonus=1,
  inserter_pickup_position={x=0,y=-4},inserter_drop_position={x=0,y=4.2},
  allow_custom_vectors=true,uses_inserter_stack_size_bonus=true,
  get_max_circuit_wire_distance=one,get_max_energy_usage=one,
  get_inserter_rotation_speed=one,get_inserter_extension_speed=one
}
local c={entities={[arm.name]={prototype=arm}},recipes={},qualities={"normal"}}
local force={recipes={},technologies={},belt_stack_size_bonus=0,inserter_stack_size_bonus=2}
script={active_mods={}}
c.hardware=Hardware.scan(c)
local function project() return Hardware.project(c,force).items[arm.name] end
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
