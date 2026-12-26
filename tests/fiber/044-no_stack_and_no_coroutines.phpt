--TEST--
A script without coroutines does not need a stack for the scheduler
--INI--
fiber.stack_size=1K
--FILE--
<?php

class Destructor
{
    public function __destruct()
    {
        echo "destructor\n";
    }
}

$object = new Destructor;
register_shutdown_function(function () {
    echo "shutdown function\n";
});

echo "script\n";

?>
--EXPECT--
script
shutdown function
destructor
