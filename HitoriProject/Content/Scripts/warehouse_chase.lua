local RepathInterval = 0.2
local RepathDistance = 0.5
local CatchRadius = 1.08
local WarningRadius = 5.5
local WarningResetRadius = 7.0
local ExitRadius = 0.95
local FloorHeight = 0.02
local ExitPosition = FVector(11.25, 13.1, FloorHeight)

local hud, status
local finished = false
local restartWasDown = false
local timeUntilRepath = 0.25
local lastGoal
local warned = false

local function DistanceSquared2D(a, b)
    local x, y = a.x - b.x, a.y - b.y
    return x * x + y * y
end

function BeginPlay()
    restartWasDown = IsInputKeyDown("R")
    hud = CreateWidget("Content/UI/WarehouseChase.widget")
    if hud then
        status = hud:Find("ChaseStatus")
        hud:AddToViewport()
    end
end

function EndPlay()
    if hud and hud:IsValid() then hud:Destroy() end
end

local function Finish(player, escaped)
    finished = true
    obj:StopPathFollowing()
    player:StopPathFollowing()
    obj:DisableMovement()
    player:DisableMovement()
    if not escaped then
        StartCameraFade(0.0, 0.82, 0.45, 0.12, 0.005, 0.01, true)
    end
    if status then
        status:SetText(escaped and "ESCAPED   /   R TO RESTART" or "CAUGHT   /   R TO RESTART")
    end
end

function Tick(dt)
    local restartDown = IsInputKeyDown("R")
    local restartPressed = restartDown and not restartWasDown
    restartWasDown = restartDown
    if restartPressed then
        OpenLevel("WarehouseChase")
        return
    end
    if finished then return end

    local player = GetPlayerPawn()
    if not player or player.UUID == obj.UUID then return end

    local position = player.Location
    if DistanceSquared2D(position, ExitPosition) <= ExitRadius * ExitRadius then
        Finish(player, true)
        return
    end
    local rabbitDistance = DistanceSquared2D(position, obj.Location)
    if rabbitDistance <= CatchRadius * CatchRadius and obj:HasLineOfSightTo(player) then
        Finish(player, false)
        return
    end

    if rabbitDistance > WarningResetRadius * WarningResetRadius then
        warned = false
    elseif not warned and rabbitDistance <= WarningRadius * WarningRadius then
        warned = StartCameraShake(0.10)
    end

    timeUntilRepath = timeUntilRepath - dt
    if timeUntilRepath <= 0 and
        (not lastGoal or DistanceSquared2D(position, lastGoal) >= RepathDistance * RepathDistance) then
        local goal = FVector(position.x, position.y, FloorHeight)
        timeUntilRepath = RepathInterval
        if obj:RequestMoveTo(goal) then lastGoal = goal end
    end
end
