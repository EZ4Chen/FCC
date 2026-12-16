-- The graph is a view of Planner ports. A link never assigns a fraction of a flow.
local Graph={card=13, height=7}
local function links(g,focus,external)
  local edges,pairsByKey,hubs={},{},{}
  for _,n in ipairs(g.nets) do
    local function add(a,b)
      local key=a..":"..b
      local e=pairsByKey[key]
      if not e then
        e={a=a,b=b,nets={}}
        edges[#edges+1]=e
        pairsByKey[key]=e
      end
      if (#n.sources>1 or n.input and #n.sources>0) and b<=#g.lines and a~=b then e.shared=true end
      if e.nets[#e.nets]~=n.id then e.nets[#e.nets+1]=n.id end
    end
    -- A net producer may itself need a gross input. Connect its possible
    -- suppliers, without adding the per-craft return to the net balance.
    local sinks=n.sinks
    if n.returns then
      sinks={}
      local seen={}
      for _,p in ipairs(n.sinks) do sinks[#sinks+1]=p seen[p.line]=true end
      for _,p in ipairs(n.returns) do
        if not focus or p.line==focus then add(p.line,p.line) end
        if not seen[p.line] then sinks[#sinks+1]=p end
      end
    end
    if external then
      if n.input then
        for _,p in ipairs(sinks) do
          if not focus or p.line==focus then add(n.input.id,p.line) end
        end
      end
      if n.goal or n.surplus then
        for _,p in ipairs(n.sources) do
          if not focus or p.line==focus then
            if n.goal then add(p.line,n.goal.id) end
            if n.surplus then add(p.line,n.surplus.id) end
          end
        end
      end
    end
    if focus then
      local supplies,uses=false,false
      for _,p in ipairs(n.sources) do if p.line==focus then supplies=true break end end
      for _,p in ipairs(sinks) do if p.line==focus then uses=true break end end
      if supplies then for _,p in ipairs(sinks) do add(focus,p.line) end end
      if uses then for _,p in ipairs(n.sources) do add(p.line,focus) end end
    elseif #n.sources*#sinks>#n.sources+#sinks then
      -- All sources feed the same material pool. Drawing every possible
      -- source/sink pair would imply routes that Planner never specified.
      local id=#g.lines+#g.boundaries+#hubs+1
      hubs[#hubs+1]={id=id,net=n.id,role="shared",amount=n.supply}
      for _,a in ipairs(n.sources) do add(a.line,id) end
      for _,b in ipairs(sinks) do add(id,b.line) end
    else
      for _,a in ipairs(n.sources) do for _,b in ipairs(sinks) do
        add(a.line,b.line)
      end end
    end
  end
  return edges,hubs
end

local function rank(nodes,ids)
  local order={}
  local function visit(n)
    n.mark=1
    for _,e in ipairs(n.out) do
      local dst=nodes[e.b]
      if dst.mark==1 then e.feedback=true
      elseif not dst.mark then visit(dst) end
    end
    n.mark=2
    order[#order+1]=n
  end
  -- Starting at sources makes cycle breaks stable even if products come first.
  for _,id in ipairs(ids) do local n=nodes[id] if #n.ins==0 then visit(n) end end
  for _,id in ipairs(ids) do local n=nodes[id] if not n.mark then visit(n) end end
  local layers={}
  for i=#order,1,-1 do
    local n=order[i]
    for _,e in ipairs(n.out) do
      local dst=nodes[e.b]
      if not e.feedback then dst.rank=math.max(dst.rank,n.rank+1) end
    end
  end
  local last=0
  for _,id in ipairs(ids) do
    local n=nodes[id]
    if not n.boundary or n.boundary.role=="shared" then last=math.max(last,n.rank) end
  end
  for _,id in ipairs(ids) do
    local n=nodes[id]
    if n.boundary and (n.boundary.role=="goal" or n.boundary.role=="surplus") then n.rank=last+1 end
    local layer=layers[n.rank] or {}
    layer[#layer+1]=n
    n.pos=#layer
    layers[n.rank]=layer
  end
  -- Barycentric sweeps move siblings close to their common suppliers/users.
  for sweep=1,4 do
    local up=sweep%2==1
    for i=1,#layers do
      local group=layers[up and (#layers-i+1) or i]
      for _,n in ipairs(group) do
        local sum,k=0,0
        for _,e in ipairs(up and n.out or n.ins) do
          if not e.feedback then
            sum=sum+nodes[up and e.b or e.a].pos
            k=k+1
          end
        end
        n.sort=k==0 and n.pos or sum/k
      end
      table.sort(group,function(a,b) if a.sort==b.sort then return a.id<b.id end return a.sort<b.sort end)
      for j,n in ipairs(group) do n.pos=j end
    end
  end
  return layers
end

local function ports(nodes,n,list,incoming)
  local function other(e) return nodes[incoming and e.a or e.b] end
  table.sort(list,function(a,b)
    if a.feedback~=b.feedback then return not a.feedback end
    local u,v=other(a),other(b)
    if u.y==v.y then return u.id<v.id end
    return u.y<v.y
  end)
  local span=math.min(n.h-1,math.max(#list-1,math.min(4,(#list-1)*2)))
  for i,e in ipairs(list) do
    local offset=(i-1)*span/math.max(1,#list-1)
    e[incoming and "ty" or "sy"]=n.y+math.floor((n.h-span)/2+offset)
  end
end
-- Colour the line graph. A shared endpoint is a hard conflict. Crossings and
-- parallel runs are secondary conflicts, so colours can recur on remote edges.
local function paint(edges,strips)
  local order,conflict,degree={},{},{}
  for i,e in ipairs(edges) do order[i]=i conflict[i]={} degree[i]=0 e.index=i end
  local function link(a,b,weight)
    if not a or not b or a==b then return end
    local i,j=a.index,b.index
    local old=conflict[i][j] or 0
    if old>=weight then return end
    conflict[i][j],conflict[j][i]=weight,weight
    degree[i]=degree[i]+weight-old
    degree[j]=degree[j]+weight-old
  end
  local incident,colors={},{}
  for _,e in ipairs(edges) do
    for _,id in ipairs{e.a,e.b} do
      incident[id]=(incident[id] or 0)+1
      colors[id]={}
    end
  end
  for i,e in ipairs(edges) do degree[i]=(incident[e.a]+incident[e.b]-2)*1000 end
  for x,s in ipairs(strips) do
    for y,t in pairs(s.tiles) do
      link(t.edge,t.vertical,30)
      for _,p in ipairs({s.tiles[y-1] or false,(strips[x-1] and strips[x-1].tiles[y]) or false}) do
        if p then link(t.edge,p.edge,4) end
      end
    end
  end
  table.sort(order,function(a,b)
    if degree[a]==degree[b] then return a<b end
    return degree[a]>degree[b]
  end)
  local uses={}
  for _,i in ipairs(order) do
    local e=edges[i]
    local costs={}
    for j,weight in pairs(conflict[i]) do
      local color=edges[j].color
      if color then costs[color]=(costs[color] or 0)+weight end
    end
    -- A hub can have more wires than colours. Reuse a colour at that hub
    -- before causing a collision on a card with free colours left.
    local best,collisions,score=0,math.huge,math.huge
    for c=0,31 do
      local repeated=(colors[e.a][c] or 0)*(incident[e.a]>32 and 1 or 1000)
                    +(colors[e.b][c] or 0)*(incident[e.b]>32 and 1 or 1000)
      local penalty=(costs[c] or 0)+(c>=8 and 2 or 0)+(uses[c] or 0)*0.005+c*0.02
      if repeated<collisions or (repeated==collisions and penalty<score) then
        best,collisions,score=c,repeated,penalty
      end
    end
    e.color=best
    colors[e.a][best]=(colors[e.a][best] or 0)+1
    colors[e.b][best]=(colors[e.b][best] or 0)+1
    uses[best]=(uses[best] or 0)+1
  end
  for _,strip in ipairs(strips) do
    for _,t in pairs(strip.tiles) do
      local e=t.edge
      t.symbol=t.arrow and (e.feedback and 17 or e.shared and 18 or 16) or t.mask
      if t.mask==15 and t.vertical and e.color<8 and t.vertical.color<8 then
        t.cross=e.color*8+t.vertical.color
      end
    end
  end
end
function Graph.layout(g,focus,part,hide)
  local external=not hide and #g.boundaries>0
  local edges,hubs=links(g,focus,external)
  local ids,seen={},{}
  local function add(id) if not seen[id] then ids[#ids+1]=id seen[id]=true end end
  local pages=1
  if focus then
    add(focus)
    local all=edges
    pages=math.max(1,math.ceil(#all/16))
    local start=((part or 1)-1)*16+1
    edges={}
    for i=start,math.min(#all,start+15) do
      local e=all[i]
      edges[#edges+1]=e
      add(e.a) add(e.b)
    end
  else
    for i in ipairs(g.lines) do add(i) end
    if external then for _,b in ipairs(g.boundaries) do add(b.id) end end
    for _,hub in ipairs(hubs) do add(hub.id) end
  end
  local hasInput=false
  for _,b in ipairs(g.boundaries) do if seen[b.id] and b.role=="input" then hasInput=true break end end
  local nodes={}
  for _,id in ipairs(ids) do
    local b=g.boundaries[id-#g.lines]
    local hub=hubs[id-#g.lines-#g.boundaries]
    nodes[id]={id=id,rank=b and 1 or (hasInput and 2 or 1),boundary=b or hub,ins={},out={}}
  end
  for _,e in ipairs(edges) do
    table.insert(nodes[e.a].out,e)
    table.insert(nodes[e.b].ins,e)
  end
  local layers=rank(nodes,ids)
  local compact=external and #layers>=4
  local high,low,body=0,0,0
  local gaps={}
  for i=0,#layers do gaps[i]={} end
  -- Long edges travel above the cards. Feedback gets its own return channel below.
  for _,e in ipairs(edges) do
    local a,b=nodes[e.a].rank,nodes[e.b].rank
    if e.feedback then low=low+1 e.bottom=low
    elseif b>a+1 then high=high+1 e.top=high end
  end
  -- Give each incoming arrow its own row, even on a busy shared material.
  for _,group in ipairs(layers) do
    local height=-3
    for _,n in ipairs(group) do
      n.h=math.max(Graph.height,#n.ins,#n.out)
      n.y=height+3
      height=n.y+n.h
    end
    group.height=height
    body=math.max(body,height)
  end
  for _,group in ipairs(layers) do
    local y=high+1+math.floor((body-group.height)/2)
    for _,n in ipairs(group) do n.y=n.y+y end
  end
  for _,id in ipairs(ids) do
    local n=nodes[id]
    ports(nodes,n,n.ins,true)
    ports(nodes,n,n.out,false)
  end
  local h=high+2+body+low
  -- Run skip links through empty rows when they fit, reserving the roof as
  -- a fallback. Avoid collinear overlap with any adjacent group's port.
  local occupied={}
  for y=0,h-1 do occupied[y]={} end
  for _,e in ipairs(edges) do
    occupied[e.sy][nodes[e.a].rank]=true
    occupied[e.ty][nodes[e.b].rank-1]=true
  end
  for _,group in ipairs(layers) do
    for _,n in ipairs(group) do
      for y=n.y,n.y+n.h-1 do occupied[y][-n.rank]=true end
    end
  end
  local unused=high
  local function corridor(a,b,e)
    local best,cost=nil,math.huge
    for y=high+1,h-low-2 do
      local clear=true
      for i=a,b-1 do
        if occupied[y][i] or (i>a and occupied[y][-i]) then clear=false break end
      end
      if clear then
        local d=math.abs(y-e.ty)+math.abs(y-e.sy)
        if d<cost then best,cost=y,d end
      end
    end
    if not best then unused=unused-1 best=unused end
    for i=a,b-1 do occupied[best][i]=true end
    return best
  end
  local function lane(gap,y1,y2)
    local tracks=gaps[gap]
    local lo,hi=math.min(y1,y2),math.max(y1,y2)
    for i=1,#tracks+1 do
      local free=true
      for _,iv in ipairs(tracks[i] or {}) do
        if lo<=iv[2] and hi>=iv[1] then free=false break end
      end
      if free then
        tracks[i]=tracks[i] or {}
        table.insert(tracks[i],{lo,hi})
        return i
      end
    end
  end
  for _,e in ipairs(edges) do
    local a,b=nodes[e.a].rank,nodes[e.b].rank
    if e.top or e.bottom then
      e.via=e.top and corridor(a,b,e) or h-e.bottom
      e.first=lane(a,e.sy,e.via)
      e.last=lane(b-1,e.via,e.ty)
    elseif e.sy~=e.ty then e.first=lane(a,e.sy,e.ty) end
  end
  -- Skip links that used gaps between cards need no space above the graph.
  h=h-unused
  for _,n in pairs(nodes) do n.y=n.y-unused end
  for _,e in ipairs(edges) do
    e.sy,e.ty=e.sy-unused,e.ty-unused
    if e.via then e.via=e.via-unused end
  end
  local strips,tracks={},{}
  local function strip(size,group)
    strips[#strips+1]={width=size,nodes=group,tiles={}}
    return #strips
  end
  local width=0
  for i=0,#layers do
    tracks[i]={}
    local count=#gaps[i]
    local span=math.max(count+2,(i>0 and i<#layers) and (compact and 3 or 7) or (count==0 and 0 or 3))
    if count==0 and (i==0 or i==#layers) then span=0 end
    for j=1,span do
      local x=strip(1)
      tracks[i][j-math.floor((span-count)/2)]=x
    end
    width=width+span
    if i<#layers then
      local size=layers[i+1][1].boundary and 9 or (compact and 11 or Graph.card)
      local x=strip(size,layers[i+1])
      for _,n in ipairs(layers[i+1]) do n.x=x n.w=size end
      width=width+size
    end
  end
  -- Ports are directions in a bitmap: east=1, south=2, west=4, north=8.
  local function draw(x,y,d,e)
    local t=strips[x].tiles
    local v=t[y]
    if not v then v={mask=0,edge=e} t[y]=v end
    v.mask=bit32.bor(v.mask,d)
    if d==1 or d==4 then v.edge=e else v.vertical=e end
  end
  for _,e in ipairs(edges) do
    local a,b=nodes[e.a],nodes[e.b]
    local x,y=a.x+1,e.sy
    draw(x,y,4,e)
    local function go(tx,ty)
      local dx,dy=tx==x and 0 or (tx>x and 1 or -1),ty==y and 0 or (ty>y and 1 or -1)
      assert(dx==0 or dy==0)
      local fwd,rev=1,4
      if dx<0 then fwd,rev=4,1 elseif dy>0 then fwd,rev=2,8 elseif dy<0 then fwd,rev=8,2 end
      while x~=tx or y~=ty do
        draw(x,y,fwd,e)
        x,y=x+dx,y+dy
        draw(x,y,rev,e)
      end
    end
    if e.first then
      go(tracks[a.rank][e.first],y)
      go(x,e.via or e.ty)
      if e.last then go(tracks[b.rank-1][e.last],y) go(x,e.ty) end
    end
    go(b.x-1,e.ty)
    draw(x,y,1,e)
    strips[x].tiles[y].arrow=true
  end
  paint(edges,strips)
  return {strips=strips,ids=ids,nodes=nodes,edges=edges,width=width,height=h,focus=focus,
    pages=pages,loops=low,part=part or 1}
end
return Graph
