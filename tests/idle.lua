-- Run the real input handlers and client with in-memory game events.
package.path="mods/factorycc/?.lua;"..package.path
local function noop() end
local events=setmetatable({},{__index=function(_,key) return key end})
defines={events=events,mouse_button_type={left=1,right=2}}
local handlers={}
script={active_mods={base="2.1"},mod_name="factorycc",on_init=noop,on_configuration_changed=noop,
  on_load=function(f) handlers.load=f end,
  on_event=function(key,f)
    if type(key)=="table" then for _,k in ipairs(key) do handlers[k]=f end
    else handlers[key]=f end
  end}
commands={add_command=noop}
storage={}
log=noop
local screen={}
local top,buttons={},{}
local player={index=1,connected=true,locale="en",gui={screen=screen,top=top},mod_settings={port={value=2}}}
function buttons.add(b)
  assert(not buttons[b.name])
  b.valid,b.get_mod=true,function() return script.mod_name end
  buttons[b.name]=b
  return b
end
package.loaded["mod-gui"]={button_style="mod_gui_button",get_button_flow=function(p)
  assert(p==player)
  return buttons
end}
game={tick=1,ticks_played=1,players={player},get_player=function() return player end,is_multiplayer=function() return false end}
local ui={draw=function() screen.fcc_main={} end,close=function() screen.fcc_main=nil end,status=noop}
package.loaded["scripts.ui"]={en=ui}
package.loaded["scripts.build"]={version="short",build="test",api=1}
local sent,captures,clears={},0,0
local graph,packedPlan,context={},{},"test"
local captureError
package.loaded["scripts.plan"]={
  read=function() return graph,packedPlan,context end,context=function() return context end,
  capture=function(_,s,bench)
    if captureError then error("capture failed") end
    captures=captures+1
    return {token=tostring(captures),bench=bench,planner=s.packed}
  end
}
package.loaded["scripts.catalog"]={clear=function() clears=clears+1 end}
local transport={page_size=1,setting="port",bind=noop,pump=noop,poll=noop,
  valid_page_size=function(v) return v==1 end,
  stage=function(_,body,size,port)
    assert(port==2)
    if body.op=="hello" then assert(body.api==1 and #body.requires==6) end
    return {operation=body.op,page_size=size or 1,body=body}
  end,
  begin=function(session,r) sent[#sent+1]=r.operation r.session=session return r end,
  receive=function(_,e) return e end}
package.loaded["scripts.transport"]=transport
dofile("mods/factorycc/control.lua")
local client=require("scripts.client")
local function click(action,id,shift)
  handlers.on_gui_click{player_index=1,button=1,shift=shift,element={valid=true,tags={fcc=action,id=id},get_mod=function() return "factorycc" end}}
end
local function idle()
  assert(not handlers.on_tick and not handlers.on_udp_packet_received)
end
local function receive(response)
  assert(handlers.on_tick)
  response.source_port,response.player_index=2,1
  handlers.on_udp_packet_received(response)
end
handlers.load()
idle()
-- A single-player save can have the old top button even before the first import.
storage.views={}
top.fcc_toggle={destroy=function() top.fcc_toggle=nil end}
handlers.load()
handlers.on_tick()
idle()
local button=buttons.fcc_toggle
assert(not top.fcc_toggle and button.type=="sprite-button" and button.style=="mod_gui_button")
assert(button.sprite=="fcc-logo" and button.tooltip[1]=="fcc.toggle")
handlers.on_player_joined_game{player_index=1}
assert(buttons.fcc_toggle==button)
handlers.on_gui_click{player_index=1,button=1,element=button}
assert(screen.fcc_main)
click("sync")
click("tab",4)
idle()
assert(#sent==0 and captures==0)
click("cc_connect")
assert(sent[1]=="hello" and captures==0)
receive{ok=false,kind="build",version="short",build="wrong",error="mismatch"}
idle()
assert(captures==0 and client.players[1].status=="mismatch")
assert(client.players[1].error:find("API"))
click("cc_connect")
receive{ok=true,build="test",api=2,page_size=1,session="wrongapi"}
idle()
assert(captures==0 and client.players[1].status=="mismatch")
click("cc_connect")
receive{ok=true,build="other",api=1,session="old",accepts={"static"},guides={"cpu","off"},operations={"prepare"}}
idle()
assert(captures==0 and client.players[1].status=="unsupported")
local function handshake(id)
  receive{ok=true,version="short",build="other",api=1,page_size=1,session=id,
    operations={"prepare","compile","status","verify","blueprint","disconnect","future"},
    accepts={"static","future"},guides={"cpu","off","cuda","future"}}
  local c=client.players[1]
  assert(#c.accepts==1 and #c.guides==3 and c.cuda and c.backend_build=="other")
end
click("cc_connect")
click("close")
idle()
assert(captures==0 and not client.players[1])
click("toggle")
click("cc_connect")
handshake("s1")
assert(client.players[1].backend=="short")
assert(sent[#sent]=="prepare" and captures==1 and clears==1)
receive{ok=true,snapshot_id="p1",options={},settings={},supplies={},defaults={},graph={}}
idle()
local view=storage.views[1]
assert(client.players[1].form and view.packed)
click("cc_disconnect")
idle()
assert(sent[#sent]=="disconnect" and not client.players[1] and view.packed)
handlers.load()
handlers.on_tick()
idle()
assert(sent[#sent]=="disconnect" and captures==1)

-- Changing only the planning permission must never re-import, auto-connect,
-- or let an old snapshot/blueprint outlive the player's setting.
local setting=require("scripts.technology").setting
local packed=view.packed
click("cc_connect")
handshake("s2")
assert(captures==2 and client.players[1].snapshot)
handlers.on_runtime_mod_setting_changed{setting="other",player_index=1}
handlers.on_runtime_mod_setting_changed{setting=setting,player_index=2}
handlers.on_runtime_mod_setting_changed{setting=setting}
assert(client.players[1].snapshot and handlers.on_tick)
handlers.on_runtime_mod_setting_changed{setting=setting,player_index=1}
idle()
assert(not client.players[1] and sent[#sent]=="disconnect" and view.packed==packed and captures==2)
click("cc_connect")
handshake("s3")
assert(captures==3 and sent[#sent]=="prepare")
-- An explicit local export captures a new environment without modifying
-- the snapshot owned by the connected player.
local session=client.players[1].snapshot
local saved={}
helpers={table_to_json=function(value) return value end,
         write_file=function(path,data) saved[path]=data end}
player.print=noop
click("export",nil,true)
assert(saved["factorycc/bench-4-short.json"].bench and client.players[1].snapshot==session)
click("export")
assert(saved["factorycc/planner-3-short.json"]==session and not session.bench and captures==4)
receive{ok=true,snapshot_id="p3",options={},settings={},supplies={},defaults={},graph={}}
local previous=client.players[1]
previous.result={result_id="old"}
previous.devices={belts={}}
previous.tab="report"
local n=#sent
click("sync")
assert(#sent==n and previous.result and captures==4)
idle()

-- Sync replaces the plan on the original endpoint, even while paused.
player.mod_settings.port.value=3
graph,packedPlan={},{}
click("sync")
local c=client.players[1]
assert(c and c.session=="s3" and c.port==2 and #sent==n+1 and sent[#sent]=="prepare",
       "synchronization disconnected the live session")
assert(c.pending.session=="s3" and c.snapshot.planner==packedPlan and c.backend_build=="other")
assert(not c.form and not c.devices and not c.result and not c.last_compile)
assert(view.tab==4)
-- While a transfer is running, the newest plan wins without concurrent prepares.
graph,packedPlan={},{}
click("sync")
graph,packedPlan={},{}
click("sync")
assert(#sent==n+1 and not client.players[1].snapshot)
receive{ok=true,snapshot_id="obsolete",options={},settings={},supplies={},defaults={},graph={}}
c=client.players[1]
assert(#sent==n+2 and not c.form and c.pending.session=="s3" and c.snapshot.planner==packedPlan)
click("close")
receive{ok=true,snapshot_id="p4",options={},settings={},supplies={},defaults={},graph={}}
idle()
click("toggle")
assert(c.form.snapshot_id=="p4" and c.tab=="layout")
require("scripts.form").en.settings=function() return {} end
click("cc_compile")
assert(c.pending.session=="s3" and c.pending.body.snapshot_id=="p4")
receive{ok=true,job_id="job4"}
click("tab",1)
context="new research"
captureError=true
click("sync")
idle()
assert(client.players[1].session=="s3" and client.players[1].error and not client.players[1].poll_at)
captureError=false
click("sync")
assert(client.players[1].pending.session=="s3" and sent[#sent]=="prepare")
receive{ok=false,kind="session",error="expired"}
idle()
assert(not client.players[1].session and client.players[1].status=="offline")
graph,packedPlan={},{}
local before=#sent
click("sync")
assert(#sent==before)
click("cc_disconnect")
idle()
