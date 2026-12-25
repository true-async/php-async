--TEST--
A class constant evaluated by several coroutines while an autoloader waits is not taken for a self-referencing one
--FILE--
<?php

use function Async\{await, spawn, suspend};

require __DIR__ . '/../autoload/wait_until_blocked.inc';

spl_autoload_register(function (string $class) {
    suspend();
    eval("class $class { const VALUE = '$class'; }");
});

class Config
{
    const NAME = First::VALUE . '!';
    const COPY = self::NAME;
    const array TYPED = [Second::VALUE, self::COPY];
    const LOOP = Third::VALUE . self::BACK;
    const BACK = self::LOOP;
}

class User1
{
    const NAME = Config::NAME;
}

class User2
{
    const NAME = Config::NAME;
}

function together(Closure ...$functions): void
{
    echo implode(', ', array_map(outcome(...), array_map(spawn(...), $functions))), "\n";
}

together(fn () => User1::NAME, fn () => User2::NAME, fn () => constant('Config::NAME'), fn () => Config::COPY);
together(fn () => constant('Config::TYPED')[0], fn () => constant('Config::TYPED')[1], fn () => Config::TYPED[0]);
together(fn () => constant('Config::LOOP'), fn () => constant('Config::LOOP'), fn () => constant('Config::BACK'));
?>
--EXPECT--
'First!', 'First!', 'First!', 'First!'
'Second', 'First!', 'Second'
Error: Cannot declare self-referencing constant self::LOOP, Error: Cannot declare self-referencing constant self::LOOP, Error: Cannot declare self-referencing constant self::BACK
