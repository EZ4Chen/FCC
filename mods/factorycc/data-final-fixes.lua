-- LuaSpaceLocationPrototype does not expose lightning_properties at runtime.
local storms={}
for name,p in pairs(data.raw.planet or {}) do
  if p.lightning_properties then storms[name]=true end
end
data:extend{{type="mod-data",name="factorycc-worlds",data=storms}}

-- LuaFluidBoxPrototype exposes the index, but not max_pipeline_extent.
-- Keep only explicit limits. The active default is available at runtime.
local limits={}
for kind in pairs(defines.prototypes.entity) do
  for name,p in pairs(data.raw[kind] or {}) do
    local function save(box,index)
      if box and box.max_pipeline_extent then
        limits[name]=limits[name] or {}
        limits[name][tostring(index)]=box.max_pipeline_extent
      end
    end
    if p.fluid_boxes then
      for i,box in ipairs(p.fluid_boxes) do save(box,i) end
    else
      save(p.fluid_box,1)
      save(p.output_fluid_box,2)
    end
  end
end
data:extend{{type="mod-data",name="factorycc-pipelines",data=limits}}
