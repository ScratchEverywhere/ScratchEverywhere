# ScratchBox Cloud (Roku client)

A Roku channel that browses projects hosted on [ScratchBox](https://scratchbox.dev)
and runs them through an SE! Cloud gateway (`https://secloud.odysea.us.to` by default).

Requires **Roku OS 16.0+**, as we need APIs that are basically brand-new.

## Packaging and Sideloading

```sh
rm -f scratchbox-cloud.zip
zip -r scratchbox-cloud.zip manifest source components images
```

Enable [developer mode](https://developer.roku.com/dev/docs/developer-setup), then upload the zip at `http://<roku-ip>/`.
