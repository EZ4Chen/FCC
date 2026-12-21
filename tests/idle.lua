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
local player={index=1,connected=true,locale="en",gui={screen=screen}}
game={tick=1,ticks_played=1,players={player},get_player=function() return player end,is_multiplayer=function() return false end}
local ui={draw=function() screen.fcc_main={} end,close=function() screen.fcc_main=nil end,status=noop}
package.loaded["scripts.ui"]={en=ui}
package.loaded["scripts.build"]={build="test"}
local sent,captures,clears={},0,0
package.loaded["scripts.plan"]={
  read=function() return {},{},"test" end,context=function() return "test" end,
  capture=function() captures=captures+1 return {} end
}
package.loaded["scripts.catalog"]={clear=function() clears=clears+1 end}
local transport={page_size=1,port=2,bind=noop,pump=noop,poll=noop,
  valid_page_size=function(v) return v==1 end,
  stage=function(_,body,size) return {operation=body.op,page_size=size or 1} end,
  begin=function(_,r) sent[#sent+1]=r.operation return r end,
  receive=function(_,e) return e end}
package.loaded["scripts.transport"]=transport
dofile("mods/factorycc/control.lua")
local client=require("scripts.client")
local function click(action,id)
  handlers.on_gui_click{player_index=1,button=1,element={valid=true,tags={fcc=action,id=id},get_mod=function() return "factorycc" end}}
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
click("toggle")
click("sync")
click("tab",4)
idle()
assert(#sent==0 and captures==0)
click("cc_connect")
assert(sent[1]=="hello" and captures==0)
receive{ok=false,kind="build",build="wrong",error="mismatch"}
idle()
assert(captures==0 and client.players[1].status=="mismatch")
click("cc_connect")
click("close")
idle()
assert(captures==0 and not client.players[1])
click("toggle")
click("cc_connect")
receive{ok=true,build="test",page_size=1,session="s1",accepts={},guides={}}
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
