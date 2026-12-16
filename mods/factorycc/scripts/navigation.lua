-- Graph coordinates use logical GUI units. Display coordinates use physical pixels.
local N={}
local sizes={2,3,4,8,12,16,20,24,32}
N.minimum=sizes[1]
function N.prepare(s,model,w,h)
  local cell=s.cell or 16
  if s.fit or not s.cell then
    cell=N.minimum
    for _,px in ipairs(sizes) do
      if (s.fit or px<=16) and model.width*px<=w and model.height*px<=h then cell=px end
    end
  end
  local width,height=model.width*cell,model.height*cell
  local old=s.viewport
  local v={cell=cell,width=width,height=height,w=w,h=h,
    mx=math.max(0,width-w),my=math.max(0,height-h)}
  if old and old.cell~=cell and not s.fit then
    local function adjust(pos,limit,size,window)
      if size<=window then return math.floor(limit/2) end
      return math.floor((pos+window/2)*cell/old.cell-window/2+0.5)
    end
    s.x=adjust(s.x or 0,v.mx,old.width,old.w)
    s.y=adjust(s.y or 0,v.my,old.height,old.h)
  end
  s.viewport=v
  s.x=math.min(v.mx,math.max(0,s.x or 0))
  s.y=math.min(v.my,math.max(0,s.y or 0))
  s.grab=nil
  s.first=nil
  return v
end
function N.reset(s)
  s.x,s.y=0,0
  s.first,s.grab,s.viewport=nil,nil,nil
end
function N.zoom(s,action)
  local px=s.viewport.cell
  s.fit=action=="fit"
  if action=="fit" or action=="reset" then
    N.reset(s)
    s.cell=16
  elseif action=="larger" then
    for _,n in ipairs(sizes) do if n>px then s.cell=n break end end
  else
    for i=#sizes,1,-1 do if sizes[i]<px then s.cell=sizes[i] break end end
  end
end
function N.move(player,s,dx,dy)
  local frame=player.gui.screen.fcc_main
  if not (s.pan and s.tab==1 and s.viewport and frame) then return end
  local pad=frame.body.graph.canvas.pad
  if not pad then return end
  local v=s.viewport
  s.x=math.min(v.mx,math.max(0,s.x+math.floor(dx+0.5)))
  s.y=math.min(v.my,math.max(0,s.y+math.floor(dy+0.5)))
  pad.style.left_margin=-s.x
  pad.style.top_margin=-s.y
  s.first,s.grab=nil,nil
  frame.body.pan_status.caption="右键拖动后松开，或右键点取起点和终点"
end
function N.start(event)
  local s=storage.views and storage.views[event.player_index]
  if not (s and s.pan and s.tab==1 and s.viewport and event.in_gui and event.cursor_display_location) then return end
  local player=game.get_player(event.player_index)
  if not player or not player.gui.screen.fcc_main then return end
  local p=event.cursor_display_location
  s.grab={x=p.x,y=p.y,tick=event.tick}
end
function N.finish(player,s,event)
  if not (s.pan and s.tab==1 and s.viewport) then return end
  local p=event.cursor_display_location
  local frame=player.gui.screen.fcc_main
  if not p or not frame then return end
  local a=s.grab
  s.grab=nil
  if a and event.tick-a.tick>600 then a=nil end
  local scale=player.display_scale
  local function distance(q) return math.max(math.abs(p.x-q.x),math.abs(p.y-q.y))/scale end
  if a and distance(a)>=4 then
    N.move(player,s,(a.x-p.x)/scale,(a.y-p.y)/scale)
  elseif s.first then
    N.move(player,s,(s.first.x-p.x)/scale,(s.first.y-p.y)/scale)
  else
    s.first={x=p.x,y=p.y}
    frame.body.pan_status.caption="已选起点，再右键点击落点可移动产线图"
  end
end
return N
