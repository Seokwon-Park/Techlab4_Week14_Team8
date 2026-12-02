-- 시연용 AI: 0.5초마다 플레이어 위치로 NavMesh 경로를 다시 요청한다.
-- 경로가 없으면(절벽 위, 협곡 바닥 등) 로그를 남기고 제자리에 선다.
local RepathInterval = 0.5
local StopDistance = 2.0
local TimeUntilRepath = 0
local bLoggedNoPath = false

function BeginPlay()
    print("[Chaser] start")
end

function Tick(dt)
    TimeUntilRepath = TimeUntilRepath - dt
    if TimeUntilRepath > 0 then return end
    TimeUntilRepath = RepathInterval

    local player = GetPlayerPawn()
    if not player or player.UUID == obj.UUID then return end

    if (player.Location - obj.Location):Length() <= StopDistance then
        obj:StopPathFollowing()
        return
    end

    local goal = player.Location - FVector(0, 0, 1.0)
    if obj:RequestMoveTo(goal) then
        bLoggedNoPath = false
    else
        obj:StopPathFollowing()
        if not bLoggedNoPath then
            print("[Chaser] no path to player")
            bLoggedNoPath = true
        end
    end
end
