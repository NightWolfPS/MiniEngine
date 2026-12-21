-- Двигает объект туда-сюда по X и покачивает высоту — чтобы было видно, как тень следует за объектом.
-- Повесьте этот скрипт на любой объект (поле "Lua script" в Inspector).
local t, base = 0, nil

function on_start(id)
  local x, y, z = engine.get_pos(id)
  base = {x, y, z}
end

function on_update(id, dt)
  t = t + dt
  engine.set_pos(id, base[1] + math.sin(t * 0.8) * 4, base[2] + math.sin(t * 1.6) * 0.6, base[3])
end
