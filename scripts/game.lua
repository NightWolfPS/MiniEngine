-- Игровая логика уровня. Движок вызывает on_player_join(pid) для каждого подключившегося игрока
-- (в одиночной игре pid = 0) и после каждой смены сцены — заново для всех игроков.
function on_player_join(pid)
  local sx, sy, sz = engine.spawn_point(pid)     -- следующая точка спавна (объекты типа "spawn" в редакторе)
  local p = engine.spawn("Player" .. pid, "cube", sx, sy, sz)
  engine.set_scale(p, 0.8, 1.8, 0.8)
  engine.set_color(p, 0.2 + (pid * 0.3) % 0.8, 0.4, 0.9)
  engine.set_body(p, true, true, 80, true)    -- физика, динамический, масса 80, коллайдер не вращается вместе с взглядом
  engine.set_owner(p, pid)                    -- кому принадлежит (кто им управляет)
  engine.set_script(p, "scripts/player.lua")

  -- Любое оружие = дочерняя сущность со своим скриптом
  local gun = engine.spawn("Rifle", "cube", 0.4, 0.4, -0.6)
  engine.set_scale(gun, 0.12, 0.12, 0.8)
  engine.set_color(gun, 0.15, 0.15, 0.15)
  engine.attach(gun, p)
  engine.set_script(gun, "scripts/weapon.lua")
  return p
end

-- Необязательный хук: вызывается при входе любого тела в любой триггер (до выполнения его action).
-- Для триггеров с action = "lua" вся логика пишется здесь.
function on_trigger(trigger_id, body_id)
  print("trigger '" .. engine.get_name(trigger_id) .. "' <- '" .. engine.get_name(body_id) .. "'")
  -- Пример: engine.load_scene("scenes/level2.scene") — перейти на уровень из Lua
end
