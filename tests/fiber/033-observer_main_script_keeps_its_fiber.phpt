--TEST--
Fiber observers: the main script stays in its fiber, with its calls, when the scheduler starts
--EXTENSIONS--
zend_test
--INI--
zend_test.observer.enabled=1
zend_test.observer.show_output=1
zend_test.observer.observe_function_names=script,start_scheduler
zend_test.observer.fiber_init=1
zend_test.observer.fiber_switch=1
--FILE--
<?php

function start_scheduler() {
    return Async\spawn(function () {
        echo "coroutine\n";
    });
}

function script() {
    Async\await(start_scheduler());
    echo "back in the script\n";
}

/* By then the first scheduler has ended: this starts another one. */
register_shutdown_function('script');

script();

?>
--EXPECTF--
%A
<script>
  <!-- init start_scheduler() -->
  <start_scheduler>
    <!-- init Async\spawn() -->
<!-- alloc: %s -->
  </start_scheduler>
%A
coroutine
%A
back in the script
</script>
%A
<script>
  <start_scheduler>
<!-- alloc: %s -->
  </start_scheduler>
%A
coroutine
%A
back in the script
</script>
%A
