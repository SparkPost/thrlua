-- vim:ts=2:sw=2:et:ft=lua:
require('Test.More');

local ok_load, gctest = pcall(require, 'gctest');
if not ok_load or not gctest.unknown_xrefs then
  skip_all('needs the gctest module');
  return;
end

plan(4);

local DURATION = 3;
local WORKERS = 8;
local HOLD = 64;

local stop = false;
local inboxes = {};
local received, damaged, unknown = {}, {}, {};

local workers = {};
for w = 1, WORKERS do
  workers[w] = thread.create(function ()
    local inbox, boxes, ids = {}, {}, {};
    local seq, pos, r, d, u = 1, 0, 0, 0, 0;
    inboxes[w] = inbox;
    while not stop do
      local obj = inbox[seq];
      while obj do
        inbox[seq] = nil;
        pos = pos % HOLD + 1;
        boxes[pos] = { obj = obj };
        ids[pos] = seq;
        r = r + 1;
        seq = seq + 1;
        obj = inbox[seq];
      end
      for i = 1, HOLD do
        local box = boxes[i];
        if box and box.obj.id ~= ids[i] then d = d + 1 end
      end
      u = u + gctest.unknown_xrefs();
    end
    received[w] = r;
    damaged[w] = d;
    unknown[w] = u;
  end);
end

local producer = thread.create(function ()
  local sent = {};
  for w = 1, WORKERS do sent[w] = 0 end
  while not stop do
    for w = 1, WORKERS do
      local inbox = inboxes[w];
      if inbox then
        sent[w] = sent[w] + 1;
        inbox[sent[w]] = { id = sent[w] };
      end
    end
    collectgarbage('step');
  end
end);

local traces = 0;
local deadline = os.time() + DURATION;
while os.time() < deadline do
  collectgarbage('globaltrace');
  traces = traces + 1;
end
stop = true;

producer:join();
local r, d, u = 0, 0, 0;
for w = 1, WORKERS do
  workers[w]:join();
  r = r + received[w];
  d = d + damaged[w];
  u = u + unknown[w];
end
ok(traces > 0 and r > 0,
  'global traces ran while the workers received objects from another heap');
is(u, 0, 'no object kept the x-ref sense of an earlier trace');
is(d, 0, 'every received object stayed intact while a box held it');
pass('no global trace reached a freed object');
