function on_update(id, dt)
  local inp = engine.input(engine.get_owner(id))
  local speed, jump = engine.player_movement(id)
  engine.set_rot(id, 0, inp.yaw, 0)

  local y = math.rad(inp.yaw)
  local fx, fz = -math.sin(y), -math.cos(y)
  local rx, rz = math.cos(y), -math.sin(y)

  local vx, vy, vz = engine.get_vel(id)
  local moveX = fx * inp.fx + rx * inp.fz
  local moveZ = fz * inp.fx + rz * inp.fz
  local inputLength = math.sqrt(moveX * moveX + moveZ * moveZ)
  if inputLength > 1 then
    moveX = moveX / inputLength
    moveZ = moveZ / inputLength
  end

  local onGround = engine.grounded(id)
  local friction = onGround and engine.surface_friction(id) or 0.25
  local hasInput = inputLength > 0.001
  -- Surface friction controls acceleration and braking, not the requested top speed.
  -- Ice keeps momentum; rough ground slows it down more aggressively.
  local response = hasInput and (6 + friction * 10) or (friction * 12)
  local blend = 1 - math.exp(-response * math.max(dt, 0))

  local targetX = moveX * speed
  local targetZ = moveZ * speed
  vx = vx + (targetX - vx) * blend
  vz = vz + (targetZ - vz) * blend

  if inp.jump and onGround then vy = jump end
  engine.set_vel(id, vx, vy, vz)
end
