-- The plan builder is absent in the second game. Capture the unmodified
-- environment with the same snapshot code that backs Shift + Export.
local inputs=require("inputs")
local capture
if not script.active_mods["factoryplanner-test"] then
  capture=require("scripts.snapshot").capture
end
script.on_nth_tick(3,function(event)
  local force=game.forces.player
  if event.tick==3 then force.research_all_technologies() return end
  if event.tick~=6 then return end
  for name,source in pairs(helpers.json_to_table(inputs)) do
    local result
    if capture then
      result=capture(source,force,function(_,en) return en end,false,true)
    else
      result=remote.call("bench-plans","solve",name,source)
    end
    helpers.write_file(name..".json",helpers.table_to_json(result))
  end
  script.finish_test(true)
end)
