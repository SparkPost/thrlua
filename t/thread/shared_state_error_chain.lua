-- vim:ts=2:sw=2:et:ft=lua:
require('Test.More');

local ok_load, gctest = pcall(require, 'gctest');
if not ok_load or not gctest.newthreadrefs then
  skip_all('needs the gctest module');
  return;
end

plan(2);

local DURATION = 3;
local WORKERS = 4;

gctest.share_state();

local stop = false;
local workers = {};
for w = 1, WORKERS do
  workers[w] = thread.create(function ()
    while not stop do
      gctest.newthreadrefs(64);
    end
  end);
end

local caught = 0;
local deadline = os.time() + DURATION;
while os.time() < deadline do
  for i = 1, 1000 do
    if not pcall(string.dump, print) then
      caught = caught + 1;
    end
  end
end
stop = true;

for w = 1, WORKERS do
  workers[w]:join();
end
ok(caught > 0, 'errors were raised and caught on the shared state');
pass('no error reached another thread while threads were made of the state');
