-- The launcher's background battle, in the sim (game option FafreMenuBattle): AI armies fight behind the launcher.
-- The player has no army (they watch: the focus goes to no army, the map has no fog). The armies' start positions go
-- to the UI's camera once (Sync.FafreBattleSpawns, for its opening shot), every few seconds the busiest place (where
-- units of two armies meet) goes after them (Sync.FafreBattleFocus), and an army that has lost everything gets its
-- commander back at its start, so the fight goes on for as long as the launcher shows. A human army, if a launch
-- gives one, is emptied once its commander has warped in.
--
-- The launcher's Units page can ask to see a unit (the sim callback FafreBattleShowcase {bp=}): the answer
-- (Sync.FafreBattleShowcase) is a live one of that kind, the one in a fight first; with none on the map, one is brought
-- in for an army of its faction, a little out from that army's start (a ship on the nearest water), and fights on.

local ScenarioUtils = import('/lua/sim/scenarioutilities.lua')

local kCell = 48            -- the grid the busiest place is found on (map units)
local kFocusSeconds = 7     -- how often the camera gets a new place
local kRespawnSeconds = 20  -- an army without units this long gets its commander back
local kCommanders = { 'uel0001', 'ual0001', 'url0001', 'xsl0001' }

local function Watcher(brain)
    return brain.BrainType == 'Human'
end

--- The busiest place: the grid cell with most mobile units, two armies in it counting thrice; nil on an empty map.
local function Busiest(size)
    local units = GetUnitsInRect(Rect(0, 0, size[1], size[2])) or {}
    local cells = {}
    local best, bestScore = nil, 0
    for _, unit in units do
        if not unit.Dead and EntityCategoryContains(categories.MOBILE, unit) then
            local position = unit:GetPosition()
            local key = math.floor(position[1] / kCell) .. ':' .. math.floor(position[3] / kCell)
            local cell = cells[key]
            if not cell then
                cell = { x = 0, y = 0, z = 0, n = 0, count = 0, armies = {}, armyCount = 0 }
                cells[key] = cell
            end
            cell.x = cell.x + position[1]
            cell.y = cell.y + position[2]
            cell.z = cell.z + position[3]
            cell.n = cell.n + 1 -- the units the place's middle is the average of
            cell.count = cell.count + 1
            local army = unit:GetArmy()
            if not cell.armies[army] then
                cell.armies[army] = true
                cell.armyCount = cell.armyCount + 1
            end
            -- Hurt units are in a fight.
            if unit:GetHealth() < unit:GetMaxHealth() then
                cell.count = cell.count + 1
            end
        end
    end
    for _, cell in cells do
        local score = cell.count * (cell.armyCount >= 2 and 6 or 1) -- a fight beats a bigger base
        if score > bestScore then
            best, bestScore = cell, score
        end
    end
    if not best then
        return nil
    end
    return { x = best.x / best.n, y = best.y / best.n, z = best.z / best.n, fight = best.armyCount >= 2,
        units = best.n }
end

local function Respawn(brain, index)
    local name = brain.Name
    local marker = ScenarioUtils.GetMarker(name)
    if not marker or not marker.position then
        return
    end
    local faction = brain:GetFactionIndex() or 1
    local bp = kCommanders[faction] or kCommanders[1]
    local p = marker.position
    local unit = CreateUnitHPR(bp, index, p[1], p[2], p[3], 0, 0, 0)
    if unit then
        LOG('MENU BATTLE: ' .. tostring(name) .. ' had nothing left; its commander is back')
    end
end

-- The Units page's showcase: how many units were brought in (at most kShowcaseLimit in a battle).
local kShowcaseLimit = 40
local kFactionIndex = { uef = 1, aeon = 2, cybran = 3, seraphim = 4, nomads = 5 }
local broughtCount = 0
local mapSize = { 512, 512 }

local function UnitIdOf(unit)
    local bp = unit:GetBlueprint()
    return bp and bp.BlueprintId and string.lower(bp.BlueprintId) or ''
end

--- A live unit of blueprint `id`: one in a fight (hurt) first.
local function LiveOne(id)
    local best = nil
    for _, unit in (GetUnitsInRect(Rect(0, 0, mapSize[1], mapSize[2])) or {}) do
        if not unit.Dead and not unit:IsBeingBuilt() and UnitIdOf(unit) == id then
            if unit:GetHealth() < unit:GetMaxHealth() then
                return unit
            end
            best = best or unit
        end
    end
    return best
end

--- Where a unit of `bp` comes in for an army starting at `start`: out from the start towards the map's middle (land
--- and air 30, structures 45), or for a ship the nearest water deep enough around the start, in rings out to 320 (none:
--- nil).
local function PlaceFor(bp, start)
    local cx, cz = mapSize[1] / 2, mapSize[2] / 2
    local dx, dz = cx - start[1], cz - start[3]
    local length = math.sqrt(dx * dx + dz * dz)
    if length < 1 then
        dx, dz, length = 1, 0, 1
    end
    dx, dz = dx / length, dz / length
    local naval = bp.Physics and (bp.Physics.MotionType == 'RULEUMT_Water' or bp.Physics.MotionType == 'RULEUMT_SurfacingSub')
    if naval then
        for radius = 16, 320, 12 do
            local points = math.max(12, math.floor(radius / 4))
            for i = 0, points - 1 do
                local angle = i / points * 6.2832
                local x, z = start[1] + math.cos(angle) * radius, start[3] + math.sin(angle) * radius
                if x > 8 and z > 8 and x < mapSize[1] - 8 and z < mapSize[2] - 8 and
                    GetSurfaceHeight(x, z) > GetTerrainHeight(x, z) + 3 then
                    return x, GetSurfaceHeight(x, z), z
                end
            end
        end
        return nil
    end
    local structure = bp.CategoriesHash and bp.CategoriesHash.STRUCTURE
    local out = structure and 45 or 30
    local x, z = start[1] + dx * out, start[3] + dz * out
    return x, GetTerrainHeight(x, z), z
end

--- Brings a unit of `id` into the battle for an army of its faction (any army when none is); nil, why on failure.
local function BringIn(id, bp)
    if broughtCount >= kShowcaseLimit then
        return nil, 'enough units were brought in already'
    end
    local faction = kFactionIndex[string.lower(bp.General and bp.General.FactionName or '')]
    local chosen = nil
    for index, brain in ArmyBrains do
        if not Watcher(brain) and not ArmyIsCivilian(index) and not brain:IsDefeated() then
            if brain:GetFactionIndex() == faction then
                chosen = chosen and chosen.faction and chosen or { index = index, brain = brain, faction = true }
            elseif not chosen then
                chosen = { index = index, brain = brain }
            end
        end
    end
    if not chosen then
        return nil, 'no army'
    end
    local marker = ScenarioUtils.GetMarker(chosen.brain.Name)
    if not marker or not marker.position then
        return nil, 'no start position'
    end
    local x, y, z = PlaceFor(bp, marker.position)
    if not x then
        return nil, 'no water near its base'
    end
    local unit = CreateUnitHPR(id, chosen.index, x, y, z, 0, 0, 0)
    if not unit then
        return nil, 'it could not be made'
    end
    broughtCount = broughtCount + 1
    LOG(string.format('MENU BATTLE: showcase: %s brought in for %s at %.0f, %.0f', id, tostring(chosen.brain.Name), x, z))
    return unit
end

--- The sim callback FafreBattleShowcase {bp=} (the SimCallbacks.lua hook): answers with a unit of that blueprint.
function Showcase(data)
    local id = type(data) == 'table' and type(data.bp) == 'string' and string.lower(data.bp) or ''
    local bp = id ~= '' and __blueprints[id]
    if not bp then
        Sync.FafreBattleShowcase = { bp = id, none = 'not in this game' }
        return
    end
    local unit = LiveOne(id)
    local how = 'live'
    local why = nil
    if not unit then
        unit, why = BringIn(id, bp)
        how = 'brought'
    end
    if not unit then
        Sync.FafreBattleShowcase = { bp = id, none = why or 'none' }
        return
    end
    local position = unit:GetPosition()
    Sync.FafreBattleShowcase = { bp = id, id = unit:GetEntityId(), how = how, army = unit:GetArmy(),
        x = position[1], y = position[2], z = position[3] }
end

local function Spawns()
    local list = {}
    for index, brain in ArmyBrains do
        if not Watcher(brain) and not ArmyIsCivilian(index) then
            local marker = ScenarioUtils.GetMarker(brain.Name)
            if marker and marker.position then
                table.insert(list, { x = marker.position[1], y = marker.position[2], z = marker.position[3],
                    army = brain.Name })
            end
        end
    end
    return list
end

function Run(options)
    local size = ScenarioInfo.size or { 512, 512 }
    mapSize = size
    SetFocusArmy(-1)
    Sync.FafreBattleSpawns = Spawns()
    WaitTicks(2)
    -- The watcher's commander goes once its warp-in is over (the commander's own script runs on it until then).
    ForkThread(function()
        WaitSeconds(7)
        for _, brain in ArmyBrains do
            if Watcher(brain) then
                for _, unit in (brain:GetListOfUnits(categories.ALLUNITS, false) or {}) do
                    if not unit.Dead then
                        unit:Destroy()
                    end
                end
            end
        end
    end)
    LOG('MENU BATTLE: running, ' .. table.getn(ArmyBrains) .. ' armies on ' .. tostring(ScenarioInfo.name))
    local empty = {}
    local since = 0
    while true do
        WaitSeconds(1)
        since = since + 1
        for index, brain in ArmyBrains do
            if not Watcher(brain) and not ArmyIsCivilian(index) then
                local count = table.getn(brain:GetListOfUnits(categories.ALLUNITS - categories.WALL, false) or {})
                if count == 0 then
                    empty[index] = (empty[index] or 0) + 1
                    if empty[index] >= kRespawnSeconds then
                        empty[index] = 0
                        Respawn(brain, index)
                    end
                else
                    empty[index] = 0
                end
            end
        end
        if since >= kFocusSeconds then
            since = 0
            local spot = Busiest(size)
            if spot then
                Sync.FafreBattleFocus = spot
            end
        end
    end
end
