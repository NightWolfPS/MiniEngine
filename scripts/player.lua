function on_update(id, dt)
  local inp = engine.input(engine.get_owner(id))
  local speed, jump = engine.player_movement(id)
  engine.set_rot(id, 0, inp.yaw, 0)

  local y = math.rad(inp.yaw)
  local fx, fz = -math.sin(y), -math.cos(y)
  local rx, rz = math.cos(y), -math.sin(y)
  local _, vy, _ = engine.get_vel(id)
  if inp.jump and engine.grounded(id) then vy = jump end
  engine.set_vel(id,
    (fx * inp.fx + rx * inp.fz) * speed,
    vy,
    (fz * inp.fx + rz * inp.fz) * speed)
end
