--TEST--
A shutdown function does not wait for a file that a fatal error has ended
--FILE--
<?php

use function Async\{spawn, suspend};

$file = __DIR__ . '/014-require_once.php';
file_put_contents($file, '<?php class Known {} Async\suspend(); eval("class Known {}");');

register_shutdown_function(function () use ($file) {
    suspend();
    var_dump(require_once $file);
});

$first = spawn(fn () => require_once $file);
$second = spawn(fn () => require_once $file);
Async\await($second);
?>
--CLEAN--
<?php
unlink(__DIR__ . '/014-require_once.php');
?>
--EXPECTF--
Fatal error: Cannot redeclare class Known (previously declared in %s:%d) in %s on line %d
%Abool(true)
