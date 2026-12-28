-- vim:ts=2:sw=2:et:ft=lua:
require('Test.More');

local ok_load, gctest = pcall(require, 'gctest');
local lua = os.getenv('LUA_EXECUTABLE');
if not ok_load or not gctest.damage_heap_list or not lua then
  skip_all('needs the gctest module and LUA_EXECUTABLE');
  return;
end

plan(6);

local function run(setting, body)
  local script = os.tmpname();
  local f = assert(io.open(script, 'w'));
  f:write(body, "\nprint('finished')\n");
  f:close();
  local p = assert(io.popen(
    "LUA_GC_CHECK_HEAP_LISTS=" .. setting .. " " .. lua .. " " .. script ..
    " 2>&1"));
  local out = p:read('*a');
  p:close();
  os.remove(script);
  return out;
end

local WORK = [[
  local workers = {};
  for w = 1, 4 do
    workers[w] = thread.create(function ()
      local kept = {};
      for i = 1, 20000 do kept[i % 100 + 1] = { i } end
      collectgarbage('collect');
    end);
  end
  for i = 1, 20 do collectgarbage('globaltrace') end
  for w = 1, 4 do workers[w]:join() end
  collectgarbage('collect');
]];
local DAMAGE = "require('gctest').damage_heap_list();";

local out = run('1', WORK);
like(out, 'finished', 'intact lists pass the check');
unlike(out, 'damaged heap list', 'intact lists are not reported');

out = run('1', DAMAGE .. "collectgarbage('step');");
like(out, 'damaged heap list before local collection:',
  'a local collection reports the damaged list');
unlike(out, 'finished', 'a local collection aborts on the damaged list');

out = run('1', "collectgarbage('stop');" .. DAMAGE ..
  "collectgarbage('globaltraceonly');");
like(out, 'damaged heap list before global trace:',
  'a global trace reports the damaged list');

out = run('0', "collectgarbage('stop');" .. DAMAGE ..
  "collectgarbage('globaltraceonly');");
unlike(out, 'damaged heap list', 'the check is off unless it is enabled');
