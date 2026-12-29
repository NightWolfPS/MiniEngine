-- Оружие является дочерним объектом WeaponAnchor внутри Camera.
-- Его трансформация полностью наследуется от рига камеры.
local cooldown, RATE, FORCE, RANGE = 0, 0.12, 8, 100
local flash, flashPower = nil, 0

function on_start(id)
  flash = engine.spawn_light(0, 0, -0.6, 1.0, 0.75, 0.4, 0, 9)
  engine.attach(flash, id)
end

function on_update(id, dt)
  cooldown = cooldown - dt
  local owner = engine.get_owner(id)
  local player = engine.find("Player" .. owner)
  if not player or player < 0 then return end
  local inp = engine.input(owner)

  flashPower = math.max(0, flashPower - dt * 25)
  if flash then engine.set_light(flash, flashPower, 9) end

  if inp.fire and cooldown <= 0 then
    cooldown = RATE
    flashPower = 3
    local px, py, pz = engine.get_pos(player)
    local y, p = math.rad(inp.yaw), math.rad(inp.pitch)
    local dx, dy, dz = -math.sin(y) * math.cos(p), math.sin(p), -math.cos(y) * math.cos(p)
    local hit = engine.raycast(px, py + 1.55, pz, dx, dy, dz, RANGE, player)
    if hit then engine.add_vel(hit, dx * FORCE, dy * FORCE + 1, dz * FORCE) end
  end
end
