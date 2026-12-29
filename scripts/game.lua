-- Игровая логика уровня. Движок вызывает on_player_join(pid) для каждого подключившегося игрока
-- (в одиночной игре pid = 0) и после каждой смены сцены — заново для всех игроков.
function on_player_join(pid)
  local sx, sy, sz, spawner = engine.spawn_point(pid)
  local player = engine.spawn("Player" .. pid, "cube", sx, sy, sz)
  engine.configure_player(player, spawner, pid)
  return player
end

-- Необязательный хук: вызывается при входе любого тела в любой триггер (до выполнения его action).
function on_trigger(trigger_id, body_id)
  print("trigger '" .. engine.get_name(trigger_id) .. "' <- '" .. engine.get_name(body_id) .. "'")
end
