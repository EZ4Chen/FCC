local Locale=require("scripts.locale")
local Nav=require("scripts.navigation")
local Plan=require("scripts.plan")
local UI=require("scripts.ui")
local Client=require("scripts.client")
local Bench=require("scripts.workbench")
local Form=require("scripts.form")
local Diagnostics=require("scripts.diagnostics")
local function state(player)
  storage.views=storage.views or {}
  local v=storage.views[player.index] or {}
  storage.views[player.index]=v
  return v
end
local function select_line(s,id)
  s.line=id
  s.unitpage=1
  s.unit=1
end
local function refresh(player,s)
  local ok,g,packed,context=pcall(Plan.read,player,s)
  if ok and g==s.g and context==s.context and not s.error then return false end
  if not ok then
    local reason=tostring(g)
    if not s.g and s.error==reason then return false end
    s.error=reason
    g,packed,context=nil,nil,nil
  else s.error=nil end
  s.back=nil
  s.focus=nil
  s.part=1
  s.hide=false
  s.pan=false
  s.fit,s.cell=nil,nil
  Nav.reset(s)
  Client.drop(player.index)
  if s.error then Diagnostics.record(player.index,"read",s.error) end
  s.g=g
  s.packed=packed
  s.context=context
  s.tab=1
  s.net=1
  select_line(s,1)
  return true
end
local function redraw(player,s)
  UI[Locale.code(player)].draw(player,s)
  -- A paused first handshake may already have a reply by the time this
  -- screen is ready. Read the socket once, including after reopening it.
  if s.tab==4 then Client.wake(player.index) end
end
local function open(player)
  local s=state(player)
  Client.monitor(player.index,nil,true)
  redraw(player,s)
  Client.monitor(player.index)
end
local function toggle(player)
  if player.gui.screen.fcc_main then UI[Locale.code(player)].close(player)
  else open(player) end
end
local function setup(player)
  -- Rebuild the derived graph from the saved import, without syncing FP.
  -- Saved display labels must never be reused as material role IDs.
  local s=storage.views and storage.views[player.index]
  if s and s.packed then s.g=Plan.parse(s.packed,Locale.text(player)) end
  if not player.gui.top.fcc_toggle then
    local b=player.gui.top.add{type="button",name="fcc_toggle",caption="FCC",tags={fcc="toggle"}}
    b.style.width=62
  end
  player.gui.top.fcc_toggle.tooltip={"fcc.toggle"}
end
local function init()
  storage.views={}
  for _,p in pairs(game.players) do UI[Locale.code(p)].close(p) setup(p) end
end
local function changed(e)
  local element=e.element
  if not element or not element.valid or not element.tags.cc or element.get_mod()~=script.mod_name then return end
  local player=game.get_player(e.player_index)
  local c=Client.players[e.player_index]
  if not c or not c.form or Client.busy(c) then return end
  if Form[Locale.code(player)].change(c,element) then UI[Locale.code(player)].draw(player,state(player)) end
end
local function click(event)
  local e=event.element
  if not e or not e.valid then return end
  if e.tags.cc=="device_grade" and event.button==defines.mouse_button_type.left then return changed(event) end
  local a,id=e.tags.fcc,e.tags.id
  if not a or e.get_mod()~=script.mod_name then return end
  local player=game.get_player(event.player_index)
  if a=="surface" then
    if event.button==defines.mouse_button_type.right then Nav.finish(player,state(player),event) end
    return
  end
  if event.button==defines.mouse_button_type.right then return end
  if a=="toggle" then toggle(player) return end
  if a=="close" then UI[Locale.code(player)].close(player) return end
  local s=state(player)
  if a=="diagnostic" then
    local ok,msg=pcall(Diagnostics.export,player.index)
    player.print("FactoryCC  "..tostring(msg),{game_state=false,color=ok and {0.58,0.92,0.64} or {1,0.55,0.45}})
    return
  end
  if a=="health" then
    Client.monitor(player.index,nil,true)
    UI[Locale.code(player)].status(player)
    return
  end
  -- Only this button imports Planner data. Every other action operates
  -- on the plan the player can see, including while the game is paused.
  if a=="sync" then
    if refresh(player,s) then redraw(player,s) end
    return
  end
  if a=="export" then
    local ok,msg=pcall(Client.export,player,s)
    if not ok then Diagnostics.record(player.index,"capture",msg,nil,{planner=s.packed,mods=script.active_mods}) UI[Locale.code(player)].status(player) end
    player.print("FactoryCC  "..tostring(msg),{game_state=false,color=ok and {0.58,0.92,0.64} or {1,0.55,0.45}})
    return
  end
  if a:sub(1,3)=="cc_" then
    local ok,err=pcall(Bench[Locale.code(player)].act,player,s,a,id)
    if not ok then Client.error(Client.players[player.index],err) end
    redraw(player,s)
    return
  end
  if a=="smaller" or a=="larger" or a=="fit" or a=="reset" then
    Nav.zoom(s,a)
    UI[Locale.code(player)].draw(player,s)
    return
  elseif a=="pan" then
    s.pan=not s.pan
    UI[Locale.code(player)].draw(player,s)
    return
  elseif a=="west" or a=="east" or a=="north" or a=="south" then
    local dx=a=="west" and -1 or a=="east" and 1 or 0
    local dy=a=="north" and -1 or a=="south" and 1 or 0
    Nav.move(player,s,dx*s.viewport.w/2,dy*s.viewport.h/2)
    return
  end
  if s.tab==4 then Client.cancel_delivery(player.index) end
  if a~="rate" then
    s.pan=false
    if a~="line" and a~="net" and a~="back" and a~="tab" then Nav.reset(s) end
  end
  if s.g and (a=="line" or a=="focus" or a=="net" or a=="tab" and s.tab~=id) then
    s.back={tab=s.tab,line=s.line,unit=s.unit,unitpage=s.unitpage,net=s.net,focus=s.focus or false,part=s.part,hide=s.hide}
  end
  if a=="back" and s.back then
    for k,v in pairs(s.back) do s[k]=v end
    s.back=nil
  elseif not s.g then return
  elseif a=="tab" then s.tab=id
  elseif a=="line" then select_line(s,id) s.tab=2
  elseif a=="prev_line" then select_line(s,s.line-1)
  elseif a=="next_line" then select_line(s,s.line+1)
  elseif a=="unit" then s.unit=id
  elseif a=="units_prev" or a=="units_next" then
    s.unitpage=s.unitpage+(a=="units_prev" and -1 or 1)
    s.unit=(s.unitpage-1)*24+1
  elseif a=="net" then s.net=id s.tab=3
  elseif a=="prev_net" then s.net=s.net-1
  elseif a=="next_net" then s.net=s.net+1
  elseif a=="focus" then s.focus=id s.part=1 s.tab=1 s.fit,s.cell=nil,nil
  elseif a=="group_prev" then s.focus=(s.focus or 1)-1 s.part=1
  elseif a=="group_next" then s.focus=(s.focus or 1)+1 s.part=1
  elseif a=="all" then s.focus=nil s.part=1 s.fit,s.cell=nil,nil
  elseif a=="prev" then s.part=s.part-1
  elseif a=="next" then s.part=s.part+1
  elseif a=="boundary" then s.hide=not s.hide s.part=1
  elseif a=="rate" then s.minute=not s.minute
  else return end
  if s.tab==4 and s.packed then
    local ok,err=pcall(Bench[Locale.code(player)].act,player,s,"cc_open")
    if not ok then Client.error(Client.players[player.index],err) end
  end
  redraw(player,s)
end
script.on_init(init)
script.on_configuration_changed(init)
-- A newly unlocked ingredient recipe can change the cost of any layout,
-- even if the production graph itself has not changed.
script.on_event({defines.events.on_research_finished,defines.events.on_research_reversed},function(event)
  local force=event.research.force.index
  storage.research_epoch=storage.research_epoch or {}
  storage.research_epoch[force]=(storage.research_epoch[force] or 0)+1
end)
script.on_event({defines.events.on_player_created,defines.events.on_player_joined_game},function(e) setup(game.get_player(e.player_index)) end)
script.on_event(defines.events.on_player_locale_changed,function(e)
  local p=game.get_player(e.player_index)
  if p.gui.screen.fcc_main then UI[Locale.code(p)].draw(p,state(p)) end
end)
script.on_event(defines.events.on_player_removed,function(e)
  Client.drop(e.player_index)
  Client.links[e.player_index]=nil
  if storage.fcc_preferences then storage.fcc_preferences[e.player_index]=nil end
  storage.views[e.player_index]=nil
end)
script.on_event("fcc-open",function(e) toggle(game.get_player(e.player_index)) end)
commands.add_command("fcc",{"fcc.open"},function(e) if e.player_index then toggle(game.get_player(e.player_index)) end end)
script.on_event("fcc-pan-start",Nav.start)
script.on_event(defines.events.on_gui_click,click)
script.on_event(defines.events.on_gui_closed,function(e)
  if e.element and e.element.valid and e.element.name=="fcc_main" then
    local p=game.get_player(e.player_index)
    UI[Locale.code(p)].close(p)
  end
end)
script.on_event({defines.events.on_player_display_resolution_changed,defines.events.on_player_display_scale_changed},function(e)
  local p=game.get_player(e.player_index)
  if p.gui.screen.fcc_main then
    local ui=UI[Locale.code(p)]
    ui.close(p)
    ui.draw(p,state(p))
  end
end)

script.on_event({defines.events.on_gui_checked_state_changed,defines.events.on_gui_selection_state_changed,
  defines.events.on_gui_text_changed},changed)
local function advance(index,c,event)
  local p=game.get_player(index)
  if not p or not p.connected then return end
  local s=state(p)
  local ok,action=pcall(Client.advance,p,s,c,event)
  if not ok then Client.error(c,action) action=true end
  if action=="delivered" then UI[Locale.code(p)].close(p)
  elseif s.tab==4 and p.gui.screen.fcc_main then
    if action and action~="progress" then UI[Locale.code(p)].draw(p,s)
    elseif action=="progress" or game.ticks_played%15==0 then Bench[Locale.code(p)].progress(p.gui.screen.fcc_main,c) end
  end
  if action then UI[Locale.code(p)].status(p) end
end
local function monitor(index,event)
  local action=Client.monitor(index,event)
  if not action then return end
  local player=game.get_player(index)
  if not player or not player.gui.screen.fcc_main then return end
  local s=state(player)
  if action=="expired" and s.tab==4 then UI[Locale.code(player)].draw(player,s)
  else UI[Locale.code(player)].status(player) end
end
script.on_event(defines.events.on_udp_packet_received,function(e)
  monitor(e.player_index,e)
  local c=Client.players[e.player_index]
  if c and (c.pending or c.poll_at) then advance(e.player_index,c,e) end
end)
local started=false
script.on_event(defines.events.on_tick,function()
  if not started then
    started=true
    -- A saved window can show a previous build even when the native
    -- three-part Mod version stayed the same. Recreate it with this client.
    for _,p in pairs(game.players) do
      if p.gui.screen.fcc_main then UI[Locale.code(p)].close(p) open(p) end
    end
  end
  for index,link in pairs(Client.links) do
    if link.pending then monitor(index) end
  end
  for index,c in pairs(Client.players) do
    if c.pending or c.poll_at then advance(index,c) end
  end
end)
-- This heartbeat only checks the local backend. It never exports a plan.
script.on_nth_tick(360,function()
  for _,p in pairs(game.connected_players) do
    if p.gui.screen.fcc_main and Client.monitor(p.index,nil,true) then UI[Locale.code(p)].status(p) end
  end
end)
