source ./atlasbook.fish; or exit 1

function offers
    contains -- "$argv[2]" (complete -C "atlasbook $argv[1]" | string replace -r '\t.*$' '')
end

offers '--format po' pocket; or exit 1
for prefix in '--format pocket' '--layout wall' '--format=pocket' '-f wall' '-vf pocket' '-fwall' '-v' '--size 5 8' '--size=5 8' '--'
    offers "$prefix har" 'harbor map'; or exit 1
end
offers '--format wall pil' "pilot's chart"; or exit 1
for prefix in '--sheet' '--sheet=a b' '-sa b' '--folio=a b' '--archive old' '-v --sheet=a b --archive old --sheet'
    offers "$prefix har" 'harbor map'; or exit 1
end
offers '--sheet=a har' 'harbor map'; and exit 1
offers '--ar' --archive; and exit 1
offers '--size 5 har' 'harbor map'; and exit 1
offers '--format pocket harbor\ map har' 'harbor map'; and exit 1
offers '-- --format har' 'harbor map'; and exit 1
contains -- print (complete -C 'shelf --edition first pr' | string replace -r '\t.*$' ''); or exit 1
contains -- print (complete -C 'shelf --edition first -- pr' | string replace -r '\t.*$' ''); and exit 1
exit 0
