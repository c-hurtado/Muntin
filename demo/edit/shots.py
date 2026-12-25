"""The edit. cuts: (from s, to s, step) of the clip; say: (from, to, keys, words); camera: (s, zoom, x, y) in the clip's own time."""
SHOTS = [
    dict(title=2.6),
    dict(clip='dock', cuts=[(0.2, 11, 1)], say=[(0.2, 11, ['Shift', 'Drag'], 'Dock a window')]),
    dict(clip='resize', cuts=[(0, 5.7, 1)], say=[(0, 6, ['Drag'], 'Neighbors follow')]),
    dict(clip='keys', cuts=[(0, 9, 1)], say=[(0, 9, ['Win', 'Shift', '←'], 'Move windows with the keyboard')]),
    dict(clip='pages', cuts=[(0, 9.4, 1)], say=[(0, 9.5, ['Win', 'Shift', 'Wheel'], 'Zoom out to the pages')]),
    dict(clip='stage', cuts=[(0, 14, 1)], say=[(0, 14, [], 'Stage mode')]),
    dict(clip='scenes', cuts=[(0, 10.7, 1)], say=[(0, 11, [], 'Scenes')]),
    dict(clip='settings', cuts=[(0, 9, 1)], say=[(0, 9, [], 'Settings')]),
    dict(title=3.2, end=True),
]
