-- vim:ts=2:sw=2:et:ft=lua:
require('Test.More');

local ok_load, gctest = pcall(require, 'gctest');
if not ok_load or not gctest.call_on_main then
  skip_all('needs the gctest module');
  return;
end

plan(3);

local co = coroutine.create(function ()
  gctest.call_on_main(function () error('raised on the main state', 0) end);
end);

local ok, msg = pcall(coroutine.resume, co);
is(ok, false, 'the error on the main state reached its pcall');
is(msg, 'raised on the main state', 'with its message');

local ok2 = pcall(error, 'again');
is(ok2, false, 'the main state still catches errors afterwards');
