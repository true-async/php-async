--TEST--
ThreadChannel: weak references and the property table live as long as the object
--SKIPIF--
<?php
if (!PHP_ZTS) die('skip ZTS required');
if (!class_exists('Async\ThreadChannel')) die('skip ThreadChannel not available');
?>
--FILE--
<?php
/* The destructor of the object let go of them: too early when the object lives on, and never after a fatal error, when
 * no destructor runs. */
use Async\ThreadChannel;

final class Holder
{
    public ?Holder $self = null;

    public function __construct(public ThreadChannel $channel)
    {
        $this->self = $this;
    }

    public function __destruct()
    {
        $GLOBALS['kept'] = $this->channel;
    }
}

function check(string $name, WeakReference $reference, WeakMap $map): void
{
    $next = new ThreadChannel(1);
    echo "$name: ", get_debug_type($reference->get()), ', ', count($map), ' entries, the next channel has ',
        isset($map[$next]) ? 'the data of this one' : 'none', "\n";
}

/* The garbage collector destructs the channel too, but the destructor of its holder keeps it. */
$channel = new ThreadChannel(1);
get_object_vars($channel);
$before = WeakReference::create($channel);
$holder = new Holder($channel);
unset($channel, $holder);
gc_collect_cycles();
$foreign = array_map(static fn($i) => ['foreign' => $i], range(1, 10));
echo 'kept: ', count(get_object_vars($kept)), ' properties, the reference made before gives ',
    $before->get() === $kept ? 'the channel' : get_debug_type($before->get()), "\n";

$reference = WeakReference::create($kept);
$map = new WeakMap();
$map[$kept] = 1;
unset($kept);
check('dropped then', $reference, $map);

$held = new ThreadChannel(1);
$reference = WeakReference::create($held);
$map = new WeakMap();
$map[$held] = 1;
register_shutdown_function(static function () use ($reference, $map): void {
    unset($GLOBALS['held']);
    check('dropped after a fatal error', $reference, $map);
});
eval('interface A {} class B extends A {}');
?>
--EXPECTF--
kept: 0 properties, the reference made before gives the channel
dropped then: null, 0 entries, the next channel has none

Fatal error: Class B cannot extend interface A in %s on line %d
dropped after a fatal error: null, 0 entries, the next channel has none
