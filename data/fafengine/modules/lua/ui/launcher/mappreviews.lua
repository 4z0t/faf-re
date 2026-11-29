-- Pictures of maps that are not on this computer: the content server's small preview of a map by its folder name,
-- the picture FAF's own client shows for a game's map (FafLibrary_MapPreview). Every map picture of the launcher asks
-- here (Widgets.MapPicture), so a map is downloaded once per run however many tiles show it; the files stay on disk
-- for the next run. A map the content server has no preview for (a generated map, a private one) keeps the map icon.

local known = {}   -- folder (lower case) -> the picture's path, or false when there is none
local pending = {} -- folder -> true while its picture downloads or waits to be mounted
local jobs = {}    -- download id -> folder
local waiting = false -- pictures on disk that the game can't read until the folder is mounted again
local generation = 0  -- moves on when a picture came or failed: the frames waiting look again

--- The picture of map `folder`: path, nil when it can be shown; nil, true while it is on its way; nil, false when
--- there is none (or this engine can't fetch it).
function Get(folder)
    if not folder or folder == '' or not rawget(_G, 'FafLibrary_MapPreview') then
        return nil, false
    end
    local key = string.lower(folder)
    local path = known[key]
    if path then
        return path, false
    elseif path == false then
        return nil, false
    elseif pending[key] then
        return nil, true
    end
    local found, id = FafLibrary_MapPreview(key)
    if found then
        known[key] = found
        return found, false
    end
    if id and id > 0 then
        jobs[id] = key
        pending[key] = true
        return nil, true
    elseif id == 0 then
        waiting = true -- on disk from an earlier run, not mounted yet
        pending[key] = true
        return nil, true
    end
    known[key] = false
    return nil, false
end

--- Follows the downloads (called by the waiting frames each frame; once per frame is enough). When none is left, the
--- new pictures are mounted and the generation moves on.
local lastPoll = -1
function Poll()
    local now = GetSystemTimeSeconds()
    if now == lastPoll then
        return
    end
    lastPoll = now
    local busy = false
    local ended = false
    for id, key in jobs do
        local job = FafLibrary_Job(id)
        if job and job.state == 'working' then
            busy = true
        else
            jobs[id] = nil
            ended = true
            if job and job.state == 'done' then
                waiting = true
            else
                known[key] = false -- no preview there: not asked for again in this run
                pending[key] = nil
                LOG('LAUNCHER: map preview ' .. key .. ': ' .. tostring(job and job.message or 'no answer'))
            end
        end
    end
    if not busy and waiting then
        waiting = false
        FafLibrary_MountThumbnails()
        for key in pending do
            pending[key] = nil -- asked again: now readable
        end
        ended = true
    end
    if ended then
        generation = generation + 1
    end
end

--- Moves on each time pictures came or failed.
function Generation()
    return generation
end

--- How many previews are on their way (tests).
function Pending()
    local count = 0
    for _ in pending do
        count = count + 1
    end
    return count
end
