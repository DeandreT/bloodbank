# Collect a result while an older task waits

With Blood 0.0.27, run these commands from the repository root to build a
separate consumer using the local Perfusion source:

```sh
demo=$(mktemp -d)
cp -R examples/perfusion/completions "$demo/"
mkdir "$demo/perfusion"
for file in channel group host net tasks time topic; do
    cp "libraries/perfusion/$file.blood" "$demo/perfusion/"
done
sed '/^    toolchain:/d' libraries/perfusion/package.blood > "$demo/perfusion/package.blood"
cat > "$demo/workspace.blood" <<'EOF'
Workspace {
    toolchain: "0.0.27"
    members: ["completions", "perfusion"]
}
EOF
(cd "$demo" && blood pkg lock && blood build completions.main -o completion-example && ./completion-example)
```

The program exits silently on success. The first job signals that it has
started and waits for cancellation. The controller probes the queue, gets
the second job's answer first, then cancels and receives the first job's
typed failure.
