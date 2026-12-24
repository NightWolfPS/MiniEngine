-- Хитскан-оружие. Оружие закреплено на отдельном дочернем узле камеры.
local cooldown, RATE, FORCE, RANGE = 0, 0.12, 8, 100
local flash, flashPower = nil, 0
local pivot = nil
local baseX, baseY, baseZ = 0.4, 0.4, -0.6
local baseRotX, baseRotY, baseRotZ = 0, 0, 0
local CAMERA_PIVOT_Y = 0.7

function on_start(id)
  -- Сохраняем настройки слота до перестройки иерархии.
  baseX, baseY, baseZ = engine.get_pos(id)
  baseRotX, baseRotY, baseRotZ = engine.get_rot(id)

  local player = engine.get_parent(id)
  if not player or player < 0 then return end

  -- Узел камеры наследует yaw игрока, а его собственный pitch
  -- совпадает с pitch камеры рендерера.
  pivot = engine.spawn("WeaponCameraPivot", "none", 0, CAMERA_PIVOT_Y, 0)
  engine.attach(pivot, player)
  engine.attach(id, pivot)

  -- Переводим исходную позицию слота в координаты относительно pivot.
  engine.set_pos(id, baseX, baseY - CAMERA_PIVOT_Y, baseZ)
  engine.set_rot(id, baseRotX, baseRotY, baseRotZ)

  flash = engine.spawn_light(0, 0, -0.6, 1.0, 0.75, 0.4, 0, 9)
  engine.attach(flash, id)
end

function on_update(id, dt)
  cooldown = cooldown - dt
  if not pivot or not engine.exists(pivot) then return end

  local player = engine.get_parent(pivot)
  if not player or player < 0 then return end
  local inp = engine.input(engine.get_owner(player))

  -- Поворот всего узла, а не ручной пересчёт позиции оружия.
  engine.set_rot(pivot, inp.pitch, 0, 0)

  flashPower = math.max(0, flashPower - dt * 25)
  if flash then engine.set_light(flash, flashPower, 9) end

  if inp.fire and cooldown <= 0 then
    cooldown = RATE
    flashPower = 3
    local px, py, pz = engine.get_pos(player)
    local y, p = math.rad(inp.yaw), math.rad(inp.pitch)
    local dx, dy, dz = -math.sin(y) * math.cos(p), math.sin(p), -math.cos(y) * math.cos(p)
    local hit = engine.raycast(px, py + CAMERA_PIVOT_Y, pz, dx, dy, dz, RANGE, player)
    if hit then engine.add_vel(hit, dx * FORCE, dy * FORCE + 1, dz * FORCE) end
  end
end
