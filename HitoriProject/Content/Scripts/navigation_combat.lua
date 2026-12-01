local MaxHealth = 100
local EnemyDamage = 15
local PlayerDamage = 25
local EnemyRange = 1.00
local PlayerRange = 1.85
local Windup = 0.25
local RepathInterval = 0.2
local RepathDistance = 0.50 
local LastRequestedGoal = nil
local DeathAnimation = "Content/Models/UAL1_Standard/UAL1_Standard_Armature_Death01.anim.bin"

local PlayerHealth, EnemyHealth = MaxHealth, MaxHealth
local EnemyCooldown, PlayerCooldown = 0, 0
local EnemyHitIn, PlayerHitIn
local TimeUntilRepath = 0
local AttackWasDown, RestartWasDown = false, false
local RoundEnded = false
local Hud, PlayerLabel, EnemyLabel, StatusLabel

local function UpdateHud()
    if PlayerLabel then PlayerLabel:SetText(("PLAYER   %03d / %d"):format(PlayerHealth, MaxHealth)) end
    if EnemyLabel then EnemyLabel:SetText(("ENEMY    %03d / %d"):format(EnemyHealth, MaxHealth)) end
end

function BeginPlay()
    Hud = CreateWidget("Content/UI/NavigationCombat.widget")
    if not Hud then return end

    PlayerLabel = Hud:Find("PlayerHealth")
    EnemyLabel = Hud:Find("EnemyHealth")
    StatusLabel = Hud:Find("RoundStatus")
    UpdateHud()
    Hud:AddToViewport()
end

function EndPlay()
    if Hud and Hud:IsValid() then Hud:Destroy() end
end

local function CanHit(attacker, target, range)
    return (target.Location - attacker.Location):Length() <= range
        and attacker:HasLineOfSightTo(target)
end

local function FaceTarget(actor, target)
    local direction = target.Location - actor.Location
    actor.Rotation = FRotator(0, math.deg(math.atan(direction.y, direction.x)), 0)
end

local function PlayHitReaction(actor)
    local graph = actor:GetAnimGraph()
    if graph then
        graph:SetBool("IsAttacking", false)
        graph:SetBool("IsHit", true)
    end
end

local function IsReactingToHit(actor)
    local graph = actor:GetAnimGraph()
    return graph and graph:GetBool("IsHit")
end

local function FinishRound(player, playerWon)
    RoundEnded = true
    obj:StopPathFollowing()
    player:StopPathFollowing()

    local defeated = playerWon and obj or player
    defeated:DisableMovement()
    defeated:PlayAnimation(DeathAnimation)

    if StatusLabel then
        StatusLabel:SetText(playerWon and "VICTORY  /  R TO RESTART" or "DEFEAT  /  R TO RESTART")
    end
end

function Tick(dt)
    local restartDown = IsInputKeyDown("R")
    local restartPressed = restartDown and not RestartWasDown
    RestartWasDown = restartDown
    if restartPressed then
        OpenLevel("NavigationTest")
        return
    end
    if RoundEnded then return end

    local player = GetPlayerPawn()
    if not player or player.UUID == obj.UUID then return end

    local attackDown = IsInputKeyDown("LeftMouseButton")
    local attackPressed = attackDown and not AttackWasDown
    AttackWasDown = attackDown
    PlayerCooldown = math.max(0, PlayerCooldown - dt)
    EnemyCooldown = math.max(0, EnemyCooldown - dt)
    TimeUntilRepath = TimeUntilRepath - dt

    if PlayerHitIn then
        PlayerHitIn = PlayerHitIn - dt
        if PlayerHitIn <= 0 then
            PlayerHitIn = nil
            if CanHit(player, obj, PlayerRange) then
                EnemyHealth = math.max(0, EnemyHealth - PlayerDamage)
                UpdateHud()
                if EnemyHealth == 0 then
                    FinishRound(player, true)
                    return
                end
                EnemyHitIn = nil
                PlayHitReaction(obj)
            end
        end
    end

    if EnemyHitIn then
        EnemyHitIn = EnemyHitIn - dt
        if EnemyHitIn <= 0 then
            EnemyHitIn = nil
            if CanHit(obj, player, EnemyRange) then
                PlayerHealth = math.max(0, PlayerHealth - EnemyDamage)
                UpdateHud()
                if PlayerHealth == 0 then
                    FinishRound(player, false)
                    return
                end
                PlayerHitIn = nil
                PlayHitReaction(player)
            end
        end
    end

    if attackPressed and PlayerCooldown == 0 and not IsReactingToHit(player) then
        PlayerCooldown = 0.9
        PlayerHitIn = Windup
        if CanHit(player, obj, PlayerRange) then
            player:StopPathFollowing()
            FaceTarget(player, obj)
        end
    end

    if CanHit(obj, player, EnemyRange) then
        obj:StopPathFollowing()
        LastRequestedGoal = nil
        TimeUntilRepath = 0
        if EnemyCooldown == 0 and not IsReactingToHit(obj) then
            FaceTarget(obj, player)
            local graph = obj:GetAnimGraph()
            if graph then graph:SetBool("IsAttacking", true) end
            EnemyCooldown = 1.2
            EnemyHitIn = Windup
        end
    elseif not EnemyHitIn and TimeUntilRepath <= 0 then
        local goal = player.Location - FVector(0, 0, 1.0)
        local shouldRepath = LastRequestedGoal == nil

        if LastRequestedGoal then
            local dx = goal.x - LastRequestedGoal.x
            local dy = goal.y - LastRequestedGoal.y
            shouldRepath = dx * dx + dy * dy >= RepathDistance * RepathDistance
        end

        if shouldRepath then
            LastRequestedGoal = goal
            TimeUntilRepath = RepathInterval
            obj:RequestMoveTo(goal)
        end
    end
end
