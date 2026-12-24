local Locale=require("scripts.locale")
-- Keep the diagnosed revision in memory until the user asks to export it.
-- Selection and transport state never enter the report.
local Build=require("scripts.build")
local D={last={}}
local serial=0

function D.record(index,op,reason,detail,snapshot,request,assessment)
  local tr=Locale.text(index)
  if game.is_multiplayer() then return end
  serial=serial+1
  local stages={read=tr("读取当前工厂","Reading current factory"),capture=tr("采集机器与配方","Capturing machines and recipes"),prepare=tr("导入计划","Importing plan"),hello=tr("连接后端","Connecting to backend"),
    compile=tr("编译蓝图","Compiling blueprint"),verify=tr("复核蓝图","Verifying blueprint"),status=tr("读取编译进度","Reading compilation progress"),blueprint=tr("交付蓝图","Delivering blueprint"),form=tr("检查编译设置","Checking compiler settings")}
  local d=detail or {id="FCC-M-"..game.ticks_played.."-"..serial,source="mod",operation=op,
    stage=stages[op] or op,code="mod."..op,error=tostring(reason)}
  local r={schema="factorycc.diagnostic.v1",diagnostic=d,mods=script.active_mods,client=Build,
           tick=game.tick,snapshot=snapshot,assessment=assessment}
  if request then
    if request.settings then r.settings=helpers.json_to_table(helpers.table_to_json(request.settings)) end
    r.accept=request.accept
  end
  D.last[index]=r
  log(("%s [%s] %s · %s"):format(d.id,d.code,d.stage,d.error))
end

local function clear_notes(floor)
  for _,line in ipairs(floor.lines or {}) do
    line.comment=nil
    if line.class=="Floor" then clear_notes(line) end
  end
end
function D.export(index)
  local tr=Locale.text(index)
  local report=assert(D.last[index],tr("没有可导出的诊断报告。","There is no diagnostic report to export."))
  local copy=helpers.json_to_table(helpers.table_to_json(report))
  local snap=copy.snapshot
  if snap then
    snap.token,snap.signature=nil,nil
    local factory=snap.planner
    factory.name,factory.notes,factory.blueprint_strings="FactoryCC",nil,nil
    if factory.top_floor then clear_notes(factory.top_floor) end
  end
  local tag=copy.diagnostic.id
  assert(type(tag)=="string" and tag:match("^FCC%-[%w%-]+$") and #tag<=64,tr("诊断编号无效。","Invalid diagnostic ID."))
  local path="factorycc/reports/"..tag.."-"..Build.version..".json"
  helpers.write_file(path,helpers.table_to_json(copy),false,index)
  return tr("已保存到 script-output/","Saved to script-output/")..path
end
return D
