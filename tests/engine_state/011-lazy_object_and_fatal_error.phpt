--TEST--
A fatal error in the initializer of a lazy object leaves the object lazy for the shutdown functions
--FILE--
<?php

use function Async\{spawn, suspend};

class Service
{
    public $host = 'default';
}

$fails = true;
$object = new ReflectionClass(Service::class)->newLazyGhost(function ($object) use (&$fails) {
    $object->host = 'half';
    suspend();

    if ($fails) {
        $fails = false;
        eval('class Service {}');
    }

    $object->host = 'db';
});

register_shutdown_function(function () use ($object) {
    echo "\n", $object->host, "\n";
});

$waits = spawn(fn () => $object->host);
echo $object->host;
?>
--EXPECTF--
Fatal error: Cannot redeclare class Service (previously declared in %s:%d) in %s on line %d
%Adb
