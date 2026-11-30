local RepathInterval = 0.5
local TimeUntilRepath = 0

function Tick(dt)
    TimeUntilRepath = TimeUntilRepath - dt
    if TimeUntilRepath > 0 then
        return
    end
    TimeUntilRepath = RepathInterval

    local player = GetPlayerPawn()
    if not player or player.UUID == obj.UUID then
        return
    end

    local playerFeet = player.Location - FVector(0, 0, 1.0)
    obj:RequestMoveTo(playerFeet)
end