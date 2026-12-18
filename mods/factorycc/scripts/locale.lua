local L={}
local function chinese(zh,en) return zh end
local function english(zh,en) return en end

function L.code(player)
  if type(player)=="number" then player=game.get_player(player) end
  return player.locale:sub(1,2)=="zh" and "zh" or "en"
end
function L.text(player)
  return L.code(player)=="zh" and chinese or english
end

-- Build static captions and formatters once. Player state stays in the
-- controller, so opening a view never changes another player's language.
function L.view(build)
  return {zh=build(chinese,"zh"),en=build(english,"en")}
end
return L
