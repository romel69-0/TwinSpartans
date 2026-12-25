// How hard everyone hits, and health back for every kill. As it comes it changes nothing: set it in the F4 panel.
const dealt = mod.option('Enemies take x', { value: 1, min: 0.1, max: 10, step: 0.1 });
const taken = mod.option('Kratos takes x', { value: 1, min: 0, max: 10, step: 0.1 });
const healed = mod.option('Health per kill', { value: 0, min: 0, max: 50, step: 1 });

on('damage', hit => { hit.amount *= hit.target === kratos ? taken.value : dealt.value; });
on('kill', target => { if (target !== kratos && healed.value) kratos.heal(healed.value); });
