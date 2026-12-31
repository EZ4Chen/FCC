local Locale=require("scripts.locale")
-- A single outstanding page per request. All session and transfer data is
-- runtime-local, so loading a save cannot resume an obsolete server session.
local T={version=1,setting="factorycc-backend-port",defaultPort=18433,page_size=3584}
local MAX_BYTES=16*1024*1024
local RETRY_TICKS=20
local ATTEMPTS=6  -- Initial send plus five retries

function T.valid_page_size(value)
  return type(value)=="number" and value%1==0 and value>0 and value<=T.page_size
end

local function checksum(data)
  local a,b=1,0
  for i=1,#data do
    a=a+data:byte(i)
    b=b+a
    if i%4096==0 then a=a%65521 b=b%65521 end
  end
  return b%65521*65536+a%65521
end

local function transmit(r)
  helpers.send_udp(r.port,r.wire,r.player)
  r.deadline=game.ticks_played+RETRY_TICKS
  r.attempts=r.attempts+1
end
local function send(r)
  local tr=Locale.text(r.player)
  local wire={v=T.version,player=r.player,session=r.session,request=r.id}
  -- Keep discovery and the build handshake independent of UI settings.
  -- Once connected, even a rejected upload page needs the player's locale.
  if r.session~="" then wire.locale=r.locale end
  if r.download then
    wire.pull=r.download.next
  else
    local first=(r.page-1)*r.page_size+1
    wire.page=r.page
    wire.pages=r.pages
    wire.size=#r.payload
    wire.checksum=r.checksum
    wire.data=r.payload:sub(first,first+r.page_size-1)
  end
  r.wire=helpers.table_to_json(wire)
  assert(#r.wire<=4096,tr("本机通信页过长","Local communication page is too large"))
  r.attempts=0
  transmit(r)
end
function T.stage(index,body,page_size,port)
  page_size=page_size or T.page_size
  local tr=Locale.text(index)
  storage.cc_request=(storage.cc_request or 0)+1
  local id=game.tick.."-"..index.."-"..storage.cc_request
  local raw=helpers.table_to_json(body)
  if #raw>64*1024*1024 then error(tr("请求超出本机编译服务的传输上限。","Request exceeds the local compiler's transfer limit."),0) end
  local payload=helpers.encode_string(raw)
  if not payload or #payload>MAX_BYTES then error(tr("请求超出本机编译服务的传输上限。","Request exceeds the local compiler's transfer limit."),0) end
  return {id=id,player=index,locale=Locale.code(index),port=port,
    operation=body.op,payload=payload,checksum=checksum(payload),page=1,page_size=page_size,pages=math.ceil(#payload/page_size)}
end
function T.begin(session,r)
  r.session=session or ""
  send(r)
  return r
end
function T.resume(r)
  r.attempts=0
  transmit(r)
end
-- Input actions still run when Factory Planner pauses the simulation.
-- One loopback datagram schedules the next input frame, never a synchronous
-- wait. The UDP server learned this socket from recvfrom during hello.
function T.bind(c,port,id)
  local tr=Locale.text(c.index)
  if type(port)~="number" or port%1~=0 or port<1 or port>65535 or port==c.port then
    error(tr("无法确认游戏接收端口，请检查本机后端版本。","Cannot confirm the game's listening port. Check the backend version."),0)
  end
  c.game_port=port
  c.frame_message=helpers.table_to_json({factorycc_frame=id})
end
function T.pump(c)
  if not c or not (c.pending or c.poll_at) then return end
  if c.game_port then
    if c.scheduled==game.ticks_played then return end
    c.scheduled=game.ticks_played
    helpers.send_udp(c.game_port,c.frame_message,c.index)
  end
  helpers.recv_udp(c.index)
end
function T.poll(r)
  local tr=Locale.text(r.player)
  if game.ticks_played>=r.deadline then
    if r.attempts>=ATTEMPTS then
      return {ok=false,kind="timeout",error=tr("本机 UDP ","Local UDP ")..r.port..
        tr(" 未响应。请单独启动 FactoryCC 并核对后端端口。游戏启动参数只开启游戏端口。"," did not reply. Start FactoryCC separately and check its port. The launch option only opens Factorio's port.")}
    end
    transmit(r)
  end
end

local function invalid(r)
  local tr=Locale.text(r.player)
  return {ok=false,kind="protocol",error=tr("本机编译服务的响应不完整或校验失败。","The local compiler response is incomplete or failed its checksum.")}
end
function T.receive(r,event)
  if event.source_port~=r.port or event.player_index~=r.player or #event.payload>4096 then return end
  local p=helpers.json_to_table(event.payload)
  if type(p)~="table" or p.request~=r.id or p.player~=r.player or p.session~=r.session then return end
  if p.error then return {ok=false,kind=p.kind,error=p.error} end
  if p.v~=T.version then return invalid(r) end
  -- Retransmitting the final page can meet the original operation in flight.
  -- Count only unanswered retries. This acknowledgement never commits a result.
  if p.pending==true and not r.download and r.page==r.pages then
    r.attempts=1
    r.deadline=game.ticks_played+RETRY_TICKS
    return
  end
  if p.ack then
    if not r.download and r.page<r.pages and p.ack==r.page then
      r.page=r.page+1
      send(r)
    end
    return
  end
  if r.page~=r.pages or p.page~=(r.download and r.download.next or 1) then return end
  if r.operation=="hello" and not r.download and p.page_size~=nil then
    if not T.valid_page_size(p.page_size) then return invalid(r) end
    r.page_size=p.page_size
  end
  if type(p.size)~="number" or p.size<=0 or p.size>MAX_BYTES
    or p.pages~=math.ceil(p.size/r.page_size) or type(p.data)~="string"
    or #p.data~=math.min(r.page_size,p.size-(p.page-1)*r.page_size)
    or type(p.checksum)~="number" then return invalid(r) end
  local d=r.download
  if not d then
    d={next=1,size=p.size,checksum=p.checksum,parts={}}
    r.download=d
    r.payload=nil
  end
  if d.size~=p.size or d.checksum~=p.checksum then return invalid(r) end
  d.parts[p.page]=p.data
  if p.page<p.pages then
    d.next=p.page+1
    send(r)
    return
  end
  local encoded=table.concat(d.parts)
  if #encoded~=d.size or checksum(encoded)~=d.checksum then return invalid(r) end
  local raw=helpers.decode_string(encoded)
  local body=raw and #raw<=64*1024*1024 and helpers.json_to_table(raw)
  if type(body)~="table" or type(body.ok)~="boolean" then return invalid(r) end
  return body
end
return T
