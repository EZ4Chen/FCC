local Technology={setting="factorycc-allow-unresearched"}

function Technology.preview(player)
  return player.mod_settings[Technology.setting].value
end

-- One view of recipe and quality availability per capture. Never write to
-- the force or cache player-specific choices in the prototype catalogue.
function Technology.project(c,force,preview)
  local enabled,qualities={},{}
  for name in pairs(c.recipes) do
    local recipe=force.recipes[name]
    if recipe then enabled[name]=recipe.enabled end
  end
  if preview then
    -- A disabled recipe may have been removed by a mod. Only include it
    -- when an outstanding technology actually grants it.
    for _,tech in pairs(force.technologies) do
      if tech.enabled and not tech.researched and not tech.prototype.hidden then
        for _,effect in pairs(tech.prototype.effects) do
          if effect.type=="unlock-recipe" then
            local name=effect.recipe
            if enabled[name]==false and not c.recipes[name].hidden then enabled[name]=true end
          end
        end
      end
    end
  end
  for _,name in ipairs(c.qualities) do
    if name=="normal" or preview or force.is_quality_unlocked(name) then qualities[name]=true end
  end
  -- Omitting the force asks the game for the full quality distribution.
  return {enabled=enabled,qualities=qualities,roll_force=not preview and force or nil}
end
return Technology
