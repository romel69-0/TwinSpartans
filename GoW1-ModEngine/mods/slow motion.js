// B on the keyboard: slow motion for a few seconds.
const speed = mod.option('Speed', { value: 0.35, min: 0.1, max: 0.9, step: 0.05 });
const seconds = mod.option('Seconds', { value: 4, min: 1, max: 15, step: 1 });
let end = null;

on('frame', () => {
    if (!input.pressed('B')) return;
    if (end) end();                       // pressed again: begin anew
    game.timeScale = speed.value;
    end = wait(seconds.value, () => { game.timeScale = 1; });
});
on('stop', () => { game.timeScale = 1; });
