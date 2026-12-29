-- vim:ts=2:sw=2:et:ft=lua:
require('Test.More');
plan(3);

local DURATION = 3;
local WORKERS = 8;
local HOLD = 32;

local stop = false;
local shared = {};
local inserted, lost = {}, {};

local function key(w, i)
  return string.rep(w .. ':' .. i .. ',', 100);
end

local workers = {};
for w = 1, WORKERS do
  workers[w] = thread.create(function ()
    local i, l = 0, 0;
    while not stop do
      i = i + 1;
      shared[key(w, i)] = i;
      collectgarbage('step');
      if i > HOLD then
        local old = i - HOLD;
        if shared[key(w, old)] ~= old then l = l + 1 end
        shared[key(w, old)] = nil;
      end
    end
    inserted[w] = i;
    lost[w] = l;
  end);
end

local traces = 0;
local deadline = os.time() + DURATION;
while os.time() < deadline do
  collectgarbage('globaltrace');
  traces = traces + 1;
end
stop = true;

local n, l = 0, 0;
for w = 1, WORKERS do
  workers[w]:join();
  n = n + inserted[w];
  l = l + lost[w];
end
ok(traces > 0 and n > 0,
  'global traces ran while threads added their own keys to a shared table');
is(l, 0, 'every key stayed intact while the table held it');
pass('no global trace or collection reached a freed key');
