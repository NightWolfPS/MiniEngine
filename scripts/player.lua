local SPEED, JUMP = 7, 9

function on_update(id, dt)
  local inp = engine.input(engine.get_owner(id))
  engine.set_rot(id, 0, inp.yaw, 0)
  local y = math.rad(inp.yaw)
  local fx, fz = -math.sin(y), -math.cos(y)     -- вперёд
  local rx, rz =  math.cos(y), -math.sin(y)     -- вправо
  local _, vy, _ = engine.get_vel(id)
  if inp.jump and engine.grounded(id) then vy = JUMP end
  engine.set_vel(id, (fx * inp.fx + rx * inp.fz) * SPEED, vy, (fz * inp.fx + rz * inp.fz) * SPEED)
end
