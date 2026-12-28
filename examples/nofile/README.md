# Capture bytes after lowering a child's soft limit

Run this Linux example with Blood 0.0.23 and an inherited soft descriptor
limit above 256. From the Bloodbank root, stage a separate workspace:

```sh
work=$(mktemp -d)
cp -R libraries/cannula "$work/cannula"
sed -i '/^    toolchain:/d' "$work/cannula/package.blood"
mkdir "$work/nofile"
cp examples/nofile/main.blood "$work/nofile/"
cp examples/nofile/package.blood.in "$work/nofile/package.blood"
cd "$work"
cat > workspace.blood <<'EOF'
Workspace {
    members: ["cannula", "nofile"]
    toolchain: "0.0.23"
}
EOF
blood pkg lock
blood build nofile.main -o nofile-example
./nofile-example
```

Run the example without arguments. Each child lowers its own soft limit by
one at startup and checks the new value and unchanged hard ceiling before
writing any bytes. The parent checks both streams at two bytes each and
the child's exit status of 7. A second capture with a one-byte limit must
report `CaptureLimit`. The parent checks that both of its limits stayed
unchanged and exits silently with status 0 on success.
