local Locale=require("scripts.locale")
-- Session state is private to this running instance. Only the imported
-- Planner table and its graph belong to the player's persistent view.
local Plan=require("scripts.plan")
local T=require("scripts.transport")
local D=require("scripts.diagnostics")
local Build=require("scripts.build")
local C={players={},links={}}
local snapshots={}

local function request(c,body)
  c.error=nil
  c.pending=T.begin(c.session,T.stage(c.index,body))
end
local function fail(c,message,response,op)
  op=op or c.capturing and "capture" or c.pending and c.pending.operation or c.poll_at and "status" or "form"
  local request=c.submitting or c.last_compile
  if request and request.op=="verify" then
    request={settings=c.last_compile and c.last_compile.settings,accept=request.accept}
  end
  local detail=response and response.diagnostic
  D.record(c.index,op,message,detail,snapshots[c.index] or c.capture_input,request)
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

-- One capture per imported factory. Export and UDP use the same table,
-- including its measured device catalogue and prototype signature.
local function snapshot(player,s)
  require_plan(player,s)
  if not snapshots[player.index] then snapshots[player.index]=Plan.capture(player,s) end
  return snapshots[player.index]
end
function C.export(player,s)
  local tr=Locale.text(player)
  if game.is_multiplayer() then error(tr("导出编译快照仅支持单人游戏。","Compilation snapshots can only be exported in single-player."),0) end
  local data=snapshot(player,s)
  local path="factorycc/planner-"..data.token.."-"..Build.build..".json"
  helpers.write_file(path,helpers.table_to_json(data),false,player.index)
  return tr("已导出到 script-output/","Exported to script-output/")..path
end
function C.connect(player,s)
  local tr=Locale.text(player)
  local c={index=player.index}
  C.players[player.index]=c
  if game.is_multiplayer() then
    c.error=tr("本机编译仅适用于单人游戏。可继续浏览产线图。","Local compilation requires single-player. You can still browse the production graph.")
    return
  end
  require_plan(player,s)
  C.links[player.index]={}
  request(c,{op="hello",mod_version=Build.build,game_version=script.active_mods.base})
  -- Capture and encode while hello is in flight. This also gives a paused
  -- game a chance to receive the very first reply on the opening click.
  c.capturing=true
  c.capture_input={planner=s.packed,mods=script.active_mods}
  c.prepared=T.stage(c.index,{op="prepare",snapshot=snapshot(player,s)})
  c.capturing,c.capture_input=nil,nil
end
function C.drop(index)
  D.last[index]=nil
  snapshots[index]=nil
  C.players[index]=nil
end
-- A probe is independent of the compiler's session and transfer. It cannot
-- upload a plan, consume a task slot, or replace a pending compile request.
local function probe(index)
  local c=C.players[index]
  local l=C.links[index] or {build=c and c.backend,cuda=c and c.cuda}
  C.links[index]=l
  if c and (c.pending or c.poll_at) then T.pump(c) return end
  local session=c and c.session or ""
  if l.pending and l.pending.session==session then
    -- A click can be the only input frame after an offline backend starts
    -- while paused. Re-send without losing a reply already in the socket.
    T.resume(l.pending)
  else
    l.pending=T.begin(session,T.stage(index,{op="health"}))
  end
  T.pump(l)
end
local function heartbeat(index,event)
  local l=C.links[index]
  if not l or not l.pending then return end
  local r=l.pending
  local reply
  if event then reply=T.receive(r,event) else reply=T.poll(r) end
  if not reply then
    if not event then T.pump(l) end
    return
  end
  l.pending=nil
  local c=C.players[index]
  if c and (c.pending or c.poll_at or (c.session or "")~=r.session) then return end
  if not reply.ok then
    l.status=reply.kind=="timeout" and "offline" or "unsupported"
    l.build=nil
  elseif type(reply.build or reply.version)~="string" or type(reply.busy)~="boolean" or
      type(reply.cuda)~="boolean" or type(reply.attached)~="boolean" then
    l.status,l.build="unsupported",nil
  else
    l.build,l.cuda=reply.build or reply.version,reply.cuda
    l.status=reply.build~=Build.build and "mismatch" or reply.busy and "busy" or "online"
    if c and c.session and (not reply.attached or l.status=="mismatch") then
      C.players[index]=nil
      return "expired"
    end
  end
  return true
end
function C.monitor(index,event,start)
  if game.is_multiplayer() then return end
  local ok,result=pcall(start and probe or heartbeat,index,event)
  if ok then return result end
  C.links[index]={status="offline"}
  return true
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
    D.record(c.index,c.submitting.op,tr("验收未通过","Acceptance failed"),p.diagnostic,snapshots[c.index],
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
  local link=C.links[player.index]
  if link then
    if p.kind=="timeout" then link.status="offline"
    elseif p.kind=="protocol" then link.status="unsupported"
    elseif p.kind=="busy" then link.status="busy"
    else link.status="online" end
  end
  if op=="hello" and p.kind~="timeout" then
    local backend=p.build or p.version or p.diagnostic and p.diagnostic.backend
    if type(backend)~="string" then backend=nil end
    if link then link.build=backend end
    if p.build~=Build.build and (p.ok or backend or p.kind=="build") then
      if link then link.status="mismatch" end
      fail(c,tr("构建不匹配。后端 ","Build mismatch. Backend ")..tostring(backend or tr("未知","unknown"))..tr("，Mod ",", mod ")..Build.build..
        tr("。请关闭旧后端，使用与 Mod 同一套构建的程序。",". Close the old backend and start the one packaged with this mod."),p,op)
      return true
    end
  end
  if not p.ok then
    if p.kind=="timeout" then c.retry=pending end
    if p.kind=="session" then
      c.form=nil
      c.result=nil
    end
    fail(c,p.error or tr("本机编译服务拒绝了请求。","The local compiler rejected the request."),p,op)
    return true
  end
  if op=="hello" then
    if p.page_size~=T.page_size or not p.accepts or not p.guides then
      if link then link.status="unsupported" end
      error(tr("后端 ","Backend ")..tostring(p.build)..tr(" 与 Mod "," and mod ")..Build.build..tr(" 的协议不匹配。"," use different protocols."),0)
    end
    c.cuda=false
    for _,guide in ipairs(p.guides) do if guide=="cuda" then c.cuda=true end end
    if link then link.cuda=c.cuda end
    T.bind(c,p.game_port,pending.id)
    c.session=check_id(tr,p.session)
    c.backend=p.build
    c.accepts=p.accepts
    c.guides=p.guides
    require_plan(player,s)
    c.pending=T.begin(c.session,c.prepared)
    c.prepared=nil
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
    -- Importing a new plan drops the old client and download. Also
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
  if event and event.source_port~=T.port then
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
