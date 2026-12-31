local Locale=require("scripts.locale")
-- Session state is private to this running instance. Only the imported
-- Planner table and its graph belong to the player's persistent view.
local Plan=require("scripts.plan")
local T=require("scripts.transport")
local D=require("scripts.diagnostics")
local Build=require("scripts.build")
local Catalog=require("scripts.catalog")
local C={players={}}
local operations={"prepare","compile","status","verify","blueprint","disconnect"}
local function contains(list,item)
  if type(list)=="table" then
    for _,v in ipairs(list) do if v==item then return true end end
  end
  return false
end
local function supported(offered,known)
  local result={}
  for _,name in ipairs(known) do
    if contains(offered,name) then result[#result+1]=name end
  end
  return result
end

local function request(c,body)
  c.error=nil
  c.inlet_plans=nil
  c.pending=T.begin(c.session,T.stage(c.index,body,c.page_size,c.port))
end
local function fail(c,message,response,op)
  op=op or c.capturing and "capture" or c.pending and c.pending.operation or c.poll_at and "status" or "form"
  local request=c.submitting or c.last_compile
  if request and request.op=="verify" then
    request={settings=c.last_compile and c.last_compile.settings,accept=request.accept}
  end
  local detail=response and response.diagnostic
  local info=detail and detail.context and detail.context.details
  c.inlet_plans=info and info.diagnostics and info.diagnostics.inlet_plans
  D.record(c.index,op,message,detail,c.snapshot or c.capture_input,request)
  c.capture_input=nil
  c.notice=detail and detail.title
  c.error=c.notice and c.notice.." · "..message or message
  c.capturing=nil
  c.pending=nil
  c.poll_at=nil
  c.stage=nil
end
local function require_plan(player,s)
  local tr=Locale.text(player)
  if not s.packed or s.context~=Plan.context(player,s.g) then
    local c=C.players[player.index]
    if c then c.result,c.retry,c.form=nil,nil,nil end
    s.context=nil
    error(tr("阵营或科技已变化，请点击「同步 FP 规划」并重新编译。","Your force or technology changed. Click Sync FP plan and compile again."),0)
  end
end

-- The full prototype catalogue is only needed while measuring a plan.
-- A connected client owns its snapshot. An offline export owns no session.
local function capture(player,s,benchmark)
  local ok,data=pcall(Plan.capture,player,s,benchmark)
  Catalog.clear()
  if not ok then error(data,0) end
  return data
end
local function prepare(player,s,c)
  require_plan(player,s)
  c.capturing=true
  c.capture_input={planner=s.packed,mods=script.active_mods}
  c.snapshot=capture(player,s)
  c.capturing,c.capture_input=nil,nil
  request(c,{op="prepare",snapshot=c.snapshot})
end
-- A new FP plan owns a fresh form, snapshot and job state. Only the
-- negotiated connection survives. Offline imports never open a session.
function C.sync(player,s)
  local index=player.index
  local old=C.players[index]
  D.last[index]=nil
  if not old then return end
  if not old.session then
    -- A pending hello has not captured anything yet and will read s on reply.
    if not (s.packed and old.pending and old.pending.operation=="hello") then C.players[index]=nil end
    return
  end
  local c={index=index,session=old.session,port=old.port,game_port=old.game_port,
    frame_message=old.frame_message,page_size=old.page_size,backend=old.backend,
    backend_build=old.backend_build,backend_api=old.backend_api,platform=old.platform,
    architecture=old.architecture,accepts=old.accepts,guides=old.guides,cuda=old.cuda,status=old.status}
  C.players[index]=c
  if old.pending and old.pending.operation=="prepare" then
    -- The backend serializes imports per session. Drain this transfer but
    -- never install its form. Multiple edits coalesce into one new upload.
    c.pending=old.pending
    c.resync=true
  elseif s.packed then
    prepare(player,s,c)
  end
end
function C.export(player,s,benchmark)
  local tr=Locale.text(player)
  if game.is_multiplayer() then error(tr("导出编译快照仅支持单人游戏。","Compilation snapshots can only be exported in single-player."),0) end
  require_plan(player,s)
  local c=C.players[player.index]
  -- A private benchmark export must never enrich the online session,
  -- regular snapshots, or diagnostic exports with the player's settings.
  local data=not benchmark and c and c.snapshot or capture(player,s,benchmark)
  local prefix=benchmark and "factorycc/bench-" or "factorycc/planner-"
  local path=prefix..data.token.."-"..Build.version..".json"
  helpers.write_file(path,helpers.table_to_json(data),false,player.index)
  return tr("已导出到 script-output/","Exported to script-output/")..path
end
function C.drop(index)
  local c=C.players[index]
  C.players[index]=nil
  D.last[index]=nil
  -- Dropping local state must also work when the backend has already exited.
  if c and c.session then
    pcall(request,c,{op="disconnect"})
  end
end
function C.connect(player,s)
  local tr=Locale.text(player)
  C.drop(player.index)
  -- A changed preference affects the next connection. Retries, replies
  -- and disconnects always use the endpoint that owns this session.
  local c={index=player.index,port=player.mod_settings[T.setting].value}
  C.players[player.index]=c
  if game.is_multiplayer() then
    c.error=tr("本机编译仅适用于单人游戏。可继续浏览产线图。","Local compilation requires single-player. You can still browse the production graph.")
    return
  end
  require_plan(player,s)
  request(c,{op="hello",mod_version=Build.build,api=Build.api,requires=operations,game_version=script.active_mods.base})
end
function C.cancel_delivery(index)
  local c=C.players[index]
  if not c then return end
  if c.pending and c.pending.operation=="blueprint" then c.pending=nil end
  if c.retry and c.retry.operation=="blueprint" then c.retry=nil c.error=nil end
end
function C.busy(c)
  return c and (c.pending or c.poll_at or c.retry)~=nil
end

local function check_cursor(player)
  local tr=Locale.text(player)
  if not player.is_cursor_empty() then error(tr("请先收起光标中的物品，再拿取蓝图。","Clear your cursor before taking the blueprint."),0) end
end
local function deliver(player,code)
  local tr=Locale.text(player)
  check_cursor(player)
  local temp=game.create_inventory(1)
  local ok,err=pcall(function()
    local slot=temp[1]
    if slot.import_stack(code)~=0 or not slot.valid_for_read or not slot.is_blueprint or not slot.is_blueprint_setup() then
      error(tr("蓝图导入失败或缺少原型，请核对游戏版本和 Mod。","Blueprint import failed or a prototype is missing. Check the game version and mods."),0)
    end
    player.add_to_clipboard(slot)
    player.activate_paste()
  end)
  temp.destroy()
  if not ok then error(err,0) end
end
function C.deliverable(c)
  return c.result and c.result.assessment.passed and not c.result.rechecking
end
function C.submit(player,s,c,request_body)
  local tr=Locale.text(player)
  if C.busy(c) or not c.form then return end
  require_plan(player,s)
  local op=request_body.op
  if op=="compile" then
    request_body.snapshot_id=c.form.snapshot_id
  else
    if not c.result then return end
    request_body.result_id=c.result.result_id
    if op=="blueprint" then
      if not C.deliverable(c) then error(tr("请在复核通过后取图。","Wait for verification to pass before taking the blueprint."),0) end
      check_cursor(player)
    end
  end
  if op~="blueprint" then c.submitting=request_body end
  request(c,request_body)
end
function C.resume(player,s,c)
  require_plan(player,s)
  if not c.retry then return end
  if c.retry.operation=="blueprint" then check_cursor(player) end
  c.pending=c.retry
  c.retry=nil
  c.error=nil
  T.resume(c.pending)
end

local function check_id(tr,id)
  if type(id)~="string" or id=="" then error(tr("本机编译服务返回了无效标识。","The local compiler returned an invalid ID."),0) end
  return id
end
local function status(c,p)
  local tr=Locale.text(c.index)
  if p.job_id~=c.job_id then error(tr("编译任务标识不一致。","Compilation job ID mismatch."),0) end
  if p.state=="running" then
    c.stage=p.stage
    c.progress=p.progress
    c.elapsed=p.elapsed_ms
    c.poll_at=game.ticks_played+12
    return "progress"
  end
  c.poll_at=nil
  c.stage=nil
  if p.state=="rejected" or p.state=="exhausted" or p.state=="failed" then
    fail(c,p.error or tr("编译任务失败。","Compilation failed."),p,c.submitting.op)
    return true
  end
  local summary=p.summary
  local assessment=p.assessment
  if p.state~="done" or not summary or not summary.sig or not assessment or not assessment.attempts then
    error(tr("缺少编译结果或验收记录。","Missing compilation result or acceptance record."),0)
  end
  check_id(tr,p.result_id)
  if c.submitting.op=="verify" and
     (p.result_id~=c.result.result_id or summary.sig~=c.result.summary.sig) then
    error(tr("复核对象与当前蓝图不符。","Verification refers to another blueprint."),0)
  end
  local last=assessment.attempts[#assessment.attempts]
  if assessment.mode~=c.submitting.accept or not last or last.sig~=summary.sig
      or (assessment.passed and assessment.accepted~=summary.sig) then
    error(tr("验收记录与当前蓝图不符。","The acceptance record refers to another blueprint."),0)
  end
  if c.submitting.op=="compile" then
    c.delivery=c.submitting.settings.delivery
    c.last_compile=c.submitting
  end
  if not assessment.passed then
    D.record(c.index,c.submitting.op,tr("验收未通过","Acceptance failed"),p.diagnostic,c.snapshot,
      {settings=c.last_compile and c.last_compile.settings,accept=c.submitting.accept},assessment)
  else D.last[c.index]=nil end
  c.result=p
  c.submitting=nil
  c.tab="report"
  return true
end

local function finish(player,s,c,p)
  local tr=Locale.text(player)
  local pending=c.pending
  local op=pending.operation
  c.pending=nil
  c.status=p.kind=="timeout" and "offline" or p.kind=="protocol" and "unsupported" or
    p.kind=="busy" and "busy" or "online"
  if c.resync and p.kind~="session" then
    c.resync=nil
    if s.packed then prepare(player,s,c) end
    return true
  end
  if op=="hello" and p.kind~="timeout" then
    local backend=p.version or p.diagnostic and p.diagnostic.backend or p.build
    if type(backend)~="string" then backend=nil end
    c.backend=backend
    c.backend_build=p.build
    c.backend_api=p.api
    if p.kind=="api" or p.kind=="capability" or p.kind=="build" or (p.ok or backend) and p.api~=Build.api then
      c.status="mismatch"
      local detail=p.kind=="capability" and p.error or
        tr("接口版本不匹配。后端 API ","API mismatch. Backend API ")..tostring(p.api or "—")..
        tr("，Mod API ",", mod API ")..Build.api..
        tr("。请将后端和 Mod 更新到相同接口版本。",". Update the backend and mod to the same API version.")
      fail(c,detail,p,op)
      return true
    end
  end
  if not p.ok then
    if p.kind=="timeout" and op~="hello" then c.retry=pending end
    if p.kind=="session" then
      c.form,c.result,c.session,c.snapshot,c.status=nil,nil,nil,nil,"offline"
    end
    fail(c,p.error or tr("本机编译服务拒绝了请求。","The local compiler rejected the request."),p,op)
    return true
  end
  if op=="hello" then
    local missing
    for _,opname in ipairs(operations) do
      if not contains(p.operations,opname) then missing=opname break end
    end
    if not contains(p.accepts,"static") then missing="static" end
    if not contains(p.guides,"off") then missing="off" end
    if not contains(p.guides,"cpu") then missing="cpu" end
    if missing then
      c.status="unsupported"
      fail(c,tr("后端缺少必要能力 ","Backend lacks required capability ")..missing,p,op)
      return true
    end
    if not T.valid_page_size(p.page_size) or p.page_size~=pending.page_size or type(p.build)~="string" or p.build=="" then
      c.status="unsupported"
      error(tr("后端 ","Backend ")..tostring(c.backend)..tr(" 与 Mod "," and mod ")..Build.version..tr(" 的协议不匹配。"," use different protocols."),0)
    end
    c.cuda=contains(p.guides,"cuda")
    c.page_size=p.page_size
    T.bind(c,p.game_port,pending.id)
    c.session=check_id(tr,p.session)
    c.platform=p.platform
    c.architecture=p.architecture
    c.accepts=supported(p.accepts,{"static","warm","cold"})
    c.guides=supported(p.guides,{"off","cpu","cuda"})
    -- Do not touch prototypes or serialize the factory until the local
    -- compiler has confirmed the API, operations and session.
    prepare(player,s,c)
  elseif op=="prepare" then
    check_id(tr,p.snapshot_id)
    if not (p.options and p.settings and p.supplies and p.defaults and p.graph) then
      error(tr("编译设置不完整，请同步更新本机后端和 Mod。","Incomplete settings. Update the backend and mod together."),0)
    end
    c.form=p
    c.tab="layout"
    c.accept="static"
  elseif op=="compile" or op=="verify" then
    c.job_id=check_id(tr,p.job_id)
    c.stage=tr("等待编译服务","Waiting for compiler")
    c.progress=nil
    c.elapsed=0
    c.poll_at=game.ticks_played+1
    if op=="compile" then c.result=nil else c.result.rechecking=true end
  elseif op=="status" then
    return status(c,p)
  elseif op=="blueprint" then
    if p.result_id~=c.result.result_id or type(p.code)~="string" then error(tr("蓝图与所选结果不符。","The blueprint does not match the selected result."),0) end
    if s.tab~=4 or not player.gui.screen.fcc_main then return false end
    -- Importing a new plan invalidates the old download. Also
    -- reject a changed research/force context while this one was in flight.
    require_plan(player,s)
    deliver(player,p.code)
    return "delivered"
  end
  return true
end
local function advance(player,s,c,event)
  if event then
    if not c.pending then return end
    local response=T.receive(c.pending,event)
    if response then return finish(player,s,c,response) end
  elseif c.pending then
    local timeout=T.poll(c.pending)
    if timeout then return finish(player,s,c,timeout) end
  elseif c.poll_at and game.ticks_played>=c.poll_at then
    request(c,{op="status",job_id=c.job_id})
    c.poll_at=nil
  end
end
function C.advance(player,s,c,event)
  if event and event.source_port~=c.port then
    if event.source_port~=c.game_port or event.payload~=c.frame_message then return end
    event=nil
  end
  local changed=advance(player,s,c,event)
  T.pump(c)
  return changed
end
function C.wake(index)
  T.pump(C.players[index])
end
function C.error(c,err)
  if c then fail(c,tostring(err)) end
end
return C
