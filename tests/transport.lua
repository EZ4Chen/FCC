-- Acknowledgements for in-flight requests do not complete them, nor does
-- unrelated traffic extend the retry window.
package.path="mods/factorycc/?.lua;"..package.path
package.loaded["scripts.locale"]={text=function() return function(_,en) return en end end}
game={ticks_played=120}
local sent,backend=0,19235
local reply={v=1,player=1,session="s",request="r",pending=true}
helpers={
  json_to_table=function() return reply end,
  send_udp=function(port) assert(port==backend) sent=sent+1 end
}
local T=require("scripts.transport")
local r={id="r",player=1,session="s",page=2,pages=2,attempts=6,deadline=120,wire="last",port=backend}
local event={player_index=1,source_port=T.defaultPort,payload="pending"}
assert(T.receive(r,event)==nil and r.deadline==120)
event.source_port=backend
reply.request="other"
assert(T.receive(r,event)==nil and r.deadline==120)
reply.request="r"
assert(T.receive(r,event)==nil and r.deadline>120 and r.attempts==1)
assert(T.poll(r)==nil and sent==0)
for i=1,5 do
  game.ticks_played=r.deadline
  assert(T.poll(r)==nil and sent==i)
end
game.ticks_played=r.deadline
local outage=T.poll(r)
assert(outage.kind=="timeout" and outage.error:find(tostring(backend)) and sent==5)

-- Page negotiation applies to the next request in this session only.
assert(T.valid_page_size(960) and T.valid_page_size(T.page_size))
assert(not T.valid_page_size(0) and not T.valid_page_size(1.2) and not T.valid_page_size(T.page_size+1))
storage={}
game.tick=42
package.loaded["scripts.locale"].code=function()return "en" end
local wire
helpers.table_to_json=function(t) wire=t return "raw" end
helpers.encode_string=function() return string.rep("z",1930) end
-- The first reply may itself need several pages, before the body is available.
local handshake={operation="hello",session="",id="h",player=1,page=1,pages=1,page_size=T.page_size,port=backend}
local encoded=string.rep("z",1930)
local expected=T.stage(1,{op="hello"},nil,backend).checksum
helpers.decode_string=function(text) assert(text==encoded) return "hello" end
helpers.json_to_table=function(text)
  if text=="hello" then return {ok=true,page_size=960} end
  return reply
end
reply={v=1,player=1,session="",request="h",page_size=960,size=#encoded,checksum=expected,pages=3}
for i=1,3 do
  reply.page=i
  reply.data=encoded:sub((i-1)*960+1,i*960)
  local body=T.receive(handshake,event)
  if i<3 then assert(not body and wire.pull==i+1)
  else assert(body.ok and body.page_size==handshake.page_size) end
end
local upload=T.begin("s",T.stage(1,{op="prepare"},handshake.page_size,backend))
assert(upload.pages==3 and wire.page==1 and #wire.data==960)
reply={v=1,player=1,session="s",request=upload.id,ack=1}
T.receive(upload,event)
assert(wire.page==2 and #wire.data==960)
reply.ack=2
T.receive(upload,event)
assert(wire.page==3 and #wire.data==10)
assert(T.stage(1,{op="prepare"},nil,backend).pages==1)
