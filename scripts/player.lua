local audioStateByPlayer = {}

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
  local audioState = audioStateByPlayer[id]
  if not audioState then
    audioState = { grounded = onGround, stepTimer = 0 }
    audioStateByPlayer[id] = audioState
  end

  if inp.jump and onGround then
    vy = jump
    engine.player_audio_event(id, "jump")
  elseif onGround and not audioState.grounded then
    engine.player_audio_event(id, "landing")
  end
  audioState.grounded = onGround

  local horizontalSpeed = math.sqrt(vx * vx + vz * vz)
  if onGround and inputLength > 0.05 and horizontalSpeed > 0.5 then
    local running = horizontalSpeed >= math.max(speed * 0.72, 1.0)
    local stepInterval = running and 0.36 or 0.52
    audioState.stepTimer = audioState.stepTimer - math.max(dt, 0)
    if audioState.stepTimer <= 0 then
      engine.player_audio_event(id, running and "running" or "footsteps")
      audioState.stepTimer = stepInterval
    end
  else
    audioState.stepTimer = 0
  end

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

  engine.set_vel(id, vx, vy, vz)
end
