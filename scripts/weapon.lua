-- Хитскан-оружие. Позиция следует за вертикальным наклоном камеры.
local cooldown, RATE, FORCE, RANGE = 0, 0.12, 8, 100
local flash, flashPower = nil, 0
local baseX, baseY, baseZ = 0.4, 0.4, -0.6
local baseRotX, baseRotY, baseRotZ = 0, 0, 0
local CAMERA_PIVOT_Y = 0.7

function on_start(id)
  baseX, baseY, baseZ = engine.get_pos(id)
  baseRotX, baseRotY, baseRotZ = engine.get_rot(id)
  flash = engine.spawn_light(0, 0, -0.6, 1.0, 0.75, 0.4, 0, 9)
  engine.attach(flash, id)
end

function on_update(id, dt)
  cooldown = cooldown - dt
  local owner = engine.get_parent(id)
  if not owner or owner < 0 then return end
  local inp = engine.input(engine.get_owner(owner))

  local p = math.rad(inp.pitch)
  local c, s = math.cos(p), math.sin(p)
  local oy, oz = baseY - CAMERA_PIVOT_Y, baseZ
  engine.set_pos(id, baseX, CAMERA_PIVOT_Y + oy * c - oz * s, oy * s + oz * c)
  engine.set_rot(id, baseRotX + inp.pitch, baseRotY, baseRotZ)

  flashPower = math.max(0, flashPower - dt * 25)
  if flash then engine.set_light(flash, flashPower, 9) end

  if inp.fire and cooldown <= 0 then
    cooldown = RATE
    flashPower = 3
    local px, py, pz = engine.get_pos(owner)
    local y = math.rad(inp.yaw)
    local dx, dy, dz = -math.sin(y) * math.cos(p), math.sin(p), -math.cos(y) * math.cos(p)
    local hit = engine.raycast(px, py + CAMERA_PIVOT_Y, pz, dx, dy, dz, RANGE, owner)
    if hit then engine.add_vel(hit, dx * FORCE, dy * FORCE + 1, dz * FORCE) end
  end
end
