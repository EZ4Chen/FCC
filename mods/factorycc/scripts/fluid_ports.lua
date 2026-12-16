local edges={{0,-1},{1,0},{0,1},{-1,0}}
local function socket(entity,box,port)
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
        return v.connection_category,source.production_type
      end
    end
  end
  error("无法匹配流体接口 "..entity.name.." "..x.."/"..y)
end

return function(entity,ports)
  local direction=entity.direction
  local w,h=entity.prototype.tile_width,entity.prototype.tile_height
  if direction==4 or direction==12 then w,h=h,w end
  for i=1,entity.fluids_count do
    local box=entity.get_fluid_box_prototype(i)
    local filter=entity.get_fluid_filter(i)
    for _,port in ipairs(entity.get_fluid_box_pipe_connections(i)) do
      if port.connection_type=='normal' then
        local groups,role=socket(entity,box,port)
        local target=port.target_position
        ports[#ports+1]={role=port.flow_direction=='input-output' and role or port.flow_direction,
          filter=filter and filter.name,index=i,direction=direction,categories=groups,
          x=target.x-entity.position.x+w/2,y=target.y-entity.position.y+h/2}
      end
    end
  end
end
