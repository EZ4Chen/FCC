local pipeline=require("scripts.pipeline")
local edges={{0,-1},{1,0},{0,1},{-1,0}}
local function socket(entity,box,port,tr)
  local turn=entity.direction/4
  local x=port.position.x-entity.position.x
  local y=port.position.y-entity.position.y
  for _,source in ipairs(box.object_name and {box} or box) do
    for _,v in ipairs(source.pipe_connections) do
      local p=v.positions[turn+1]
      local step=edges[(v.direction/4+turn)%4+1]
      if v.connection_type==port.connection_type and p and step and p.x==x and p.y==y
         and port.target_position.x==port.position.x+step[1]
         and port.target_position.y==port.position.y+step[2] then
        return v.connection_category,source.production_type,source.index
      end
    end
  end
  error(tr("无法匹配流体接口 ","Cannot match fluid port on ")..entity.name.." "..x.."/"..y)
end

return function(entity,ports,recipe,tr)
  local direction=entity.direction
  local w,h=entity.prototype.tile_width,entity.prototype.tile_height
  if direction==4 or direction==12 then w,h=h,w end
  for i=1,entity.fluids_count do
    local box=entity.get_fluid_box_prototype(i)
    local filter=entity.get_fluid_filter(i)
    for _,port in ipairs(entity.get_fluid_box_pipe_connections(i)) do
      if port.connection_type=='normal' then
        local groups,role,index=socket(entity,box,port,tr)
        local target=port.target_position
        local lo,hi
        if role~='output' then
          if entity.type=='boiler' then
            lo,hi=entity.prototype.minimum_input_temperature,entity.prototype.maximum_input_temperature
          end
          for _,v in pairs(recipe.ingredients or {}) do
            if v.type=='fluid' and filter and filter.name==v.name then
              lo=v.minimum_temperature or lo
              hi=v.maximum_temperature or hi
            end
          end
        end
        ports[#ports+1]={role=role,flow_direction=port.flow_direction,connection_type=port.connection_type,
          pipeline=port.flow_direction=="input-output" and pipeline(entity.prototype,index) or nil,
          minimum_temperature=lo,maximum_temperature=hi,
          filter=filter and filter.name,index=i,direction=direction,categories=groups,
          x=target.x-entity.position.x+w/2,y=target.y-entity.position.y+h/2}
      end
    end
  end
end
