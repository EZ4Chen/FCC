-- Segment bounds use collision boxes relative to the entity centre.
return function(p,index)
  local limits=prototypes.mod_data["factorycc-pipelines"].data[p.name]
  local box=p.collision_box
  return {limit=limits and limits[tostring(index)] or prototypes.utility_constants.default_pipeline_extent,
    bounds={box.left_top.x,box.left_top.y,box.right_bottom.x,box.right_bottom.y}}
end
