--TEST--
A fatal error in a magic method leaves no mark for the shutdown functions
--FILE--
<?php

use function Async\{spawn, suspend};

class Model
{
    public bool $fails = true;

    public function __get(string $name): string
    {
        suspend();

        if ($this->fails) {
            $this->fails = false;
            eval('class Model {}');
        }

        return "value of $name";
    }
}

$model = new Model();
register_shutdown_function(function () use ($model) {
    echo "\n", $model->user, "\n";
});

$model->user;
?>
--EXPECTF--
Fatal error: Cannot redeclare class Model (previously declared in %s:%d) in %s on line %d
%Avalue of user
