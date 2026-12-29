# Shaders from Scratch

A textbook that teaches shader development from zero with Slang and Shady. High-school math is enough: vectors,
derivatives and everything else are built up on the way. 30 chapters, each with step by step tutorials, the math
behind them, and exercises.

- `shader-book.pdf`: the book
- `projects/`: every step of every tutorial, one Shady project per chapter
- `textures/`: the images that the tutorials use
- `chapters/`: the LaTeX source

## Building it

```sh
python3 build.py            # everything
python3 build.py ch07       # only draw the pictures of one chapter, then the PDF
python3 build.py --no-pdf   # only the projects and pictures
```

Needs Shady 0.7 or later (`../build/shady`, the `PATH`, or `SHADY=path`), a GPU, Pillow, and a TeX distribution with
latexmk. Pictures that did not change are not drawn again.

The listings in the chapters are the code that runs. `build.py` takes them out of the LaTeX, puts them into Shady's
Blank template, checks the rules for portable code, and draws the pictures. So a listing that does not compile breaks
the build. The comments that start with `%!` and `%=` say what to draw; see the top of `build.py`.
