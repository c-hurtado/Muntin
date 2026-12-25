"""The edit. cuts: (from s, to s, step) of the clip, step 'each': every picture once; say: (from, to, keys, words); camera:
(s, zoom, x, y). All in the clip's own time."""
SHOTS = [
    dict(title=2.5),
    dict(clip='dock', cuts=[(.3, 2.55, 1), (2.55, 3.05, 2), (3.05, 4.85, 1), (4.85, 5.9, 2), (5.9, 7.65, 1), (7.65, 8.7, 2), (8.7, 11.1, 1)],
         say=[(.3, 4.85, ['Shift', 'Drag'], 'Drop a window at an edge: it takes that half'), (4.85, 12, ['Shift', 'Drag'], 'Drop it on a window: the two share the space')]),
    dict(clip='resize', cuts=[(.3, 12.4, 2)], say=[(.3, 13, ['Drag'], 'Pull one border, and the neighbors follow')]),
    dict(clip='keys', cuts=[(.1, 9, 1)], say=[(0, 9.5, ['Win', 'Shift', '←'], 'Move windows with the keyboard')]),
    dict(clip='pages', cuts=[(.45, .85, 1), (.85, 2.2, 'each'), (2.2, 5.1, 1), (6.0, 6.2, 1), (6.2, 7.6, 'each'), (7.6, 9.6, 'each')],
         say=[(.4, 2.2, ['Win', 'Shift', 'Wheel'], 'Zoom out: the desktop has more than one page'), (2.2, 5.6, ['Drag'], 'Take a window to another page'), (5.6, 10, ['Win', 'Shift', 'Wheel'], 'Every page keeps its own layout')]),
    dict(clip='stage', cuts=[(.4, 3.0, 1), (3.0, 3.8, 2), (3.8, 13.9, 1)],
         say=[(.4, 3.9, [], 'Stage mode: one window up front, the rest live at the side'), (3.9, 7.95, ['Click'], 'Bring one forward'), (7.95, 10.35, ['Win', '→'], 'Go through them'), (10.35, 14.5, ['Win', 'Shift', 'L'], 'Change the layout: pair, master, stage')]),
    dict(clip='scenes', cuts=[(.3, 3.4, 1), (3.4, 4.2, 2), (4.2, 7.0, 1), (7.0, 7.7, 2), (7.7, 10.2, 1)],
         say=[(.3, 5.15, ['Click'], 'Save an arrangement as a scene, and pick it later'), (5.15, 11, [], 'Its apps come back, each in its place')]),
    dict(clip='settings', cuts=[(.2, 9, 1)], say=[(0, 9.5, [], 'One window for all the settings')]),
    dict(title=3.4, end=True),
]
