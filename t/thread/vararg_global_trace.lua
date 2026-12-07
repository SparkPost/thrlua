-- vim:ts=2:sw=2:et:ft=lua:
-- A global trace walks each Lua thread's stack up to its top while that
-- thread waits in a write barrier.  Copying '...' to the stack must not move
-- the top over slots it has not written yet: the trace would read whatever
-- those slots held before.  The workers poison the slots above their top
-- before each call, so reading one faults.
require('Test.More');

local ok_load, gctest = pcall(require, 'gctest');
if not ok_load or not gctest.poison_stack then
  skip_all('needs the gctest module');
  return;
end

plan(3);

local DURATION = 3;
local WORKERS = 4;
local NARGS = 200;

local args = {};
for i = 1, NARGS do args[i] = { i } end

-- both copy '...' with the number of values known only at run time
local function count(...) return select('#', ...) end
local function relay(...) return count(...) end

local stop = false;
local calls, bad = {}, {};
local workers = {};
for w = 1, WORKERS do
  workers[w] = thread.create(function (t)
    local c, b = 0, 0;
    while not stop do
      gctest.poison_stack(3 * NARGS);
      if relay(unpack(args)) ~= NARGS then b = b + 1 end
      c = c + 1;
    end
    calls[w] = c;
    bad[w] = b;
  end);
end

local traces = 0;
local deadline = os.time() + DURATION;
while os.time() < deadline do
  collectgarbage('globaltrace');
  traces = traces + 1;
end
stop = true;

local c, b = 0, 0;
for w = 1, WORKERS do
  workers[w]:join();
  c = c + calls[w];
  b = b + bad[w];
end
ok(traces > 0 and c > 0, 'global traces ran while the workers made calls');
is(b, 0, 'every call saw all its arguments');
pass('no global trace read a stack slot before it was written');
